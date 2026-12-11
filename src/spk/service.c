// service.c - the speaker service. Runs as a thread inside SceShellUI (injected by spk.c), because only a system
// process may open the controller speaker (a payload gets 0x80260011). Plays PCM that FruityFish sends over TCP
// 127.0.0.1:SPK_PORT to the TV (the system's main output) and / or the DualSense speaker.
// Copyright (C) 2026 hadobedo. GPL-3.0-or-later (see LICENSE).
//
// Never returns from main and never calls exit(): this is ShellUI. Stops with pthread_exit on SPK_QUIT.
// One client at a time. Idle (no client / no route) it holds no audio port and blocks in accept().
#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <ps5/klog.h>
#include "proto.h"

int sceAudioOutOpen(int, int, int, uint32_t, uint32_t, uint32_t);
int sceAudioOutOutput(int, const void *);
int sceAudioOutClose(int);
int sceAudioOutSetVolume(int, uint32_t, int *);
int sceUserServiceGetForegroundUser(int *);
int scePthreadSetprio(pthread_t, int);
int scePthreadGetprio(pthread_t, int *);

#define GRAIN 256
#define RCAP  48000                    // frames buffered here (1 s: absorbs stalls of the receiving thread)
static int16_t g_ring[RCAP * 2];
static long g_rd, g_wr;                // frames, monotonic; under g_m
static pthread_mutex_t g_m = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_room = PTHREAD_COND_INITIALIZER, g_data = PTHREAD_COND_INITIALIZER;
static atomic_int g_route, g_quit, g_vol = 32768, g_padvol = -1, g_sync;   // g_sync: ms, see SPK_SYNC

#define LOG(...) klog_printf("fruityfish-spk: " __VA_ARGS__)

static uint64_t now_us(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (uint64_t)t.tv_sec * 1000000 + t.tv_nsec / 1000; }

static int g_tv = -1, g_pad = -1, g_open;   // audio thread only
static void set_ports(int mask) {
    if (!(mask & SPK_TV) && g_tv >= 0) { sceAudioOutOutput(g_tv, NULL); sceAudioOutClose(g_tv); g_tv = -1; }
    if (!(mask & SPK_PAD) && g_pad >= 0) { sceAudioOutOutput(g_pad, NULL); sceAudioOutClose(g_pad); g_pad = -1; }
    if ((mask & SPK_TV) && g_tv < 0) { g_tv = sceAudioOutOpen(0xFF, 0, 0, GRAIN, 48000, 1); LOG("tv port %#x\n", g_tv); }
    if ((mask & SPK_PAD) && g_pad < 0) {
        int user = -1; sceUserServiceGetForegroundUser(&user);
        g_pad = sceAudioOutOpen(user, 4, 0, GRAIN, 48000, 0); LOG("pad port %#x (user %#x)\n", g_pad, user);
    }
    g_open = mask;
}

// Two states. Waiting: no ports; starts playing once ~43 ms is buffered. Playing: one grain per loop (silence on
// underrun); sceAudioOutOutput blocks until the port's previous grain has played, so it is the clock. Back to
// waiting when the route is cleared or after 3 s of underrun.
static void *audio(void *arg) {
    int playing = 0, idle = 0, vol = -1, padv = -1;
    long grains = 0, under = 0; int rtv = 0, rpad = 0; uint64_t t_out = 0, t_stat = now_us();
    static int16_t st[GRAIN * 2], mono[GRAIN];
    // Bluetooth compensation: with both outputs, one of them plays from a delay line D frames behind the other
    #define DCAP 24576                        // up to 0.5 s
    static int16_t dl[DCAP * 2], late[GRAIN * 2];
    long dpos = 0; int dsync = 0;
    { int old = 0; scePthreadGetprio(pthread_self(), &old); LOG("audio thread priority %d -> 256: %#x\n", old, scePthreadSetprio(pthread_self(), 256)); }
    while (!atomic_load(&g_quit)) {
        int route = atomic_load(&g_route);
        pthread_mutex_lock(&g_m);
        if (!route) { g_rd = g_wr; pthread_cond_broadcast(&g_room); }   // no route: drop what's queued
        long have = g_wr - g_rd;
        if (!playing) {
            if (route && have >= 4800) playing = 1;   // 0.1 s pre-buffer
            else {
                struct timespec ts; clock_gettime(CLOCK_REALTIME, &ts); ts.tv_nsec += 10000000;
                if (ts.tv_nsec >= 1000000000) { ts.tv_sec++; ts.tv_nsec -= 1000000000; }
                pthread_cond_timedwait(&g_data, &g_m, &ts);
                pthread_mutex_unlock(&g_m);
                continue;
            }
        }
        long n = have < GRAIN ? have : GRAIN;
        for (long i = 0; i < n; i++) { long k = (g_rd + i) % RCAP; st[2 * i] = g_ring[2 * k]; st[2 * i + 1] = g_ring[2 * k + 1]; }
        g_rd += n;
        pthread_cond_broadcast(&g_room);
        pthread_mutex_unlock(&g_m);
        if (n < GRAIN) { memset(st + 2 * n, 0, (size_t)(GRAIN - n) * 4); under++; idle++; } else idle = 0;
        if (!route || idle > 3 * 48000 / GRAIN) { set_ports(0); playing = 0; idle = 0; continue; }
        if (route != g_open) { set_ports(route); vol = padv = -1; }
        int v = atomic_load(&g_vol), pv = atomic_load(&g_padvol);
        if (pv < 0) pv = v;
        if (v != vol || pv != padv) {
            int vv[8] = { v, v, v, v, v, v, v, v }, pp[8] = { pv, pv, pv, pv, pv, pv, pv, pv };
            if (g_tv >= 0) sceAudioOutSetVolume(g_tv, 3, vv);
            if (g_pad >= 0) sceAudioOutSetVolume(g_pad, 1, pp);
            vol = v; padv = pv;
        }
        int sync = atomic_load(&g_sync);
        if (sync != dsync) { memset(dl, 0, sizeof dl); dpos = 0; dsync = sync; LOG("sync %d ms\n", sync); }
        long d = (long)(sync < 0 ? -sync : sync) * 48;
        if (d > DCAP - GRAIN) d = DCAP - GRAIN;
        const int16_t *tv_src = st, *pad_src = st;
        // > 0: the TV waits (only with both outputs here). < 0: the controller waits, also when it plays alone: in the car
        // it is a copy of the game's radio on the TV, which is late when the TV sends its sound to Bluetooth speakers
        if (d && g_pad >= 0 && (sync < 0 || g_tv >= 0)) {   // write this grain, read the one d frames back
            for (int i = 0; i < GRAIN; i++) {
                long w = (dpos + i) % DCAP, r = (dpos + i - d + DCAP) % DCAP;
                dl[2 * w] = st[2 * i]; dl[2 * w + 1] = st[2 * i + 1];
                late[2 * i] = dl[2 * r]; late[2 * i + 1] = dl[2 * r + 1];
            }
            dpos = (dpos + GRAIN) % DCAP;
            if (sync > 0) tv_src = late; else pad_src = late;
        }
        uint64_t t0 = now_us();
        if (g_pad >= 0) {
            for (int i = 0; i < GRAIN; i++) mono[i] = (int16_t)(((int32_t)pad_src[2 * i] + pad_src[2 * i + 1]) / 2);
            rpad = sceAudioOutOutput(g_pad, mono);
        }
        if (g_tv >= 0) rtv = sceAudioOutOutput(g_tv, tv_src);
        if (g_tv < 0 && g_pad < 0) usleep(5333);          // both opens failed: keep time anyway
        t_out += now_us() - t0; grains++;
        if (now_us() - t_stat > 2000000) {
            LOG("2 s: %ld grains (%ld short), output %lu us/grain, rc tv %#x pad %#x\n",
                grains, under, grains ? (unsigned long)(t_out / grains) : 0ul, rtv, rpad);
            grains = under = 0; t_out = 0; t_stat = now_us();
        }
    }
    set_ports(0);
    LOG("audio stopped\n");
    return arg;
}

static int rd_all(int fd, void *b, size_t n) {
    uint8_t *p = b;
    while (n) { ssize_t k = recv(fd, p, n, 0); if (k <= 0) return -1; p += k; n -= (size_t)k; }
    return 0;
}

static atomic_int g_cur = -1;          // the client being served; a newer connection shuts it down
static int g_listen = -1;               // shut down on SPK_QUIT so accept() returns

// One receiving thread per client. Blocking reads only (no poll in the audio path). Stats every 2 s: what arrived
// and the longest gap between two reads, to tell a slow sender from a starved receiver.
static void *client(void *arg) {
    int c = (int)(intptr_t)arg;
    { int old = 0; scePthreadGetprio(pthread_self(), &old); LOG("receiver priority %d -> 300: %#x\n", old, scePthreadSetprio(pthread_self(), 300)); }
    int16_t buf[4096 * 2];                 // per thread: an old client's thread may still be finishing
    struct spk_hdr h;
    long rx = 0; uint64_t gap = 0, last = now_us(), t_stat = last;
    while (!atomic_load(&g_quit) && !rd_all(c, &h, sizeof h)) {
        if (h.magic != SPK_MAGIC) { LOG("bad header\n"); break; }
        uint64_t t = now_us(); if (t - last > gap) gap = t - last; last = t;
        if (t - t_stat > 2000000) {
            LOG("rx 2 s: %ld frames, longest gap %lu ms, buffered %ld\n", rx, (unsigned long)(gap / 1000), g_wr - g_rd);
            rx = 0; gap = 0; t_stat = t;
        }
        if (h.type == SPK_HELLO) { uint32_t v = SPK_VERSION; send(c, &v, 4, 0); }
        else if (h.type == SPK_STAT) { pthread_mutex_lock(&g_m); uint32_t v = (uint32_t)(g_wr - g_rd); pthread_mutex_unlock(&g_m); send(c, &v, 4, 0); }
        else if (h.type == SPK_ROUTE) { atomic_store(&g_route, (int)(h.len & 3)); LOG("route %u\n", h.len & 3); }
        else if (h.type == SPK_VOL) atomic_store(&g_vol, (int)(h.len > 32768 ? 32768 : h.len));
        else if (h.type == SPK_PADVOL) atomic_store(&g_padvol, (int)(h.len > 32768 ? 32768 : h.len));
        else if (h.type == SPK_SYNC) atomic_store(&g_sync, (int)(int32_t)h.len);
        else if (h.type == SPK_FLUSH) { pthread_mutex_lock(&g_m); g_rd = g_wr; pthread_cond_broadcast(&g_room); pthread_mutex_unlock(&g_m); }
        else if (h.type == SPK_QUIT) { LOG("quit\n"); atomic_store(&g_quit, 1); shutdown(g_listen, SHUT_RDWR); break; }
        else if (h.type == SPK_PCM) {
            uint32_t left = h.len / 4; int bad = 0;
            while (left && !bad) {
                uint32_t n = left < 4096 ? left : 4096;
                if (rd_all(c, buf, n * 4)) { bad = 1; break; }
                left -= n; rx += n;
                pthread_mutex_lock(&g_m);                 // wait for room: TCP back-pressure paces the sender
                while (RCAP - (g_wr - g_rd) < (long)n && !atomic_load(&g_quit) && atomic_load(&g_route) && atomic_load(&g_cur) == c)
                    pthread_cond_wait(&g_room, &g_m);
                if (atomic_load(&g_route)) {
                    for (uint32_t i = 0; i < n; i++) { long k = (g_wr + i) % RCAP; g_ring[2 * k] = buf[2 * i]; g_ring[2 * k + 1] = buf[2 * i + 1]; }
                    g_wr += n;
                    pthread_cond_signal(&g_data);
                }
                pthread_mutex_unlock(&g_m);
            }
            if (bad) break;
        } else { LOG("unknown message %u\n", h.type); break; }
    }
    close(c);
    int me = c;
    if (atomic_compare_exchange_strong(&g_cur, &me, -1)) {   // still the current client: stop playing
        atomic_store(&g_route, 0);
        pthread_mutex_lock(&g_m); pthread_cond_broadcast(&g_room); pthread_cond_broadcast(&g_data); pthread_mutex_unlock(&g_m);
    }
    LOG("client gone\n");
    return NULL;
}

int main(void) {
    int s = socket(AF_INET, SOCK_STREAM, 0), one = 1;
    struct sockaddr_in a;
    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET; a.sin_port = htons(SPK_PORT); a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    if (s < 0 || bind(s, (struct sockaddr *)&a, sizeof a) || listen(s, 1)) {
        LOG("port %d busy: another copy runs, leaving\n", SPK_PORT);
        if (s >= 0) close(s);
        pthread_exit(NULL);
    }
    g_listen = s;
    LOG("version %d listening on %d\n", SPK_VERSION, SPK_PORT);
    pthread_t th;
    pthread_create(&th, NULL, audio, NULL);
    while (!atomic_load(&g_quit)) {           // this thread only accepts; the newest client wins
        int c = accept(s, NULL, NULL);
        if (c < 0) { if (!atomic_load(&g_quit)) usleep(100000); continue; }
        int rb = 65536; setsockopt(c, SOL_SOCKET, SO_RCVBUF, &rb, sizeof rb);
        struct timeval to = { 3, 0 }; setsockopt(c, SOL_SOCKET, SO_RCVTIMEO, &to, sizeof to);   // a client stuck mid-message is dropped
        int old = atomic_exchange(&g_cur, c);
        if (old >= 0) { LOG("new client: dropping the old one\n"); shutdown(old, SHUT_RDWR); }
        pthread_mutex_lock(&g_m); pthread_cond_broadcast(&g_room); pthread_mutex_unlock(&g_m);
        LOG("client connected\n");
        pthread_t ct;
        if (pthread_create(&ct, NULL, client, (void *)(intptr_t)c)) { close(c); atomic_store(&g_cur, -1); continue; }
        pthread_detach(ct);
    }
    close(s);
    pthread_join(th, NULL);
    LOG("stopped\n");
    pthread_exit(NULL);
}
