// Radio passthrough (from GTA6-FM-jellyfin, same author). Copyright (C) 2026 hadobedo. GPL-3.0-or-later.
// The game decodes each radio station's song into a stream decoder whose PCM ring
// (30,720 bytes = 160 ms of 48 kHz stereo int16) is committed in 40/80 ms chunks and played >= 64 ms later.
// This thread follows the chain
//   radio [+0xF68] station -> pairs (+0xA20 owner / +0xA28 record, i < 8) whose owner is one of the
//   station's track objects (station +0x20..+0x38) -> record +0x48 streaming slot -> stream player
//   (pool [0xE133F80], +0x68 == slot index) -> decoder (+0x60) -> ring (+0x100) + header (+0x138)
// and, every time the target station's decoder commits n new bytes, overwrites them with n bytes from our
// queue (or silence on underrun). The game does everything else: emitter position, muffling, volume, fades,
// and the car keeps "playing" when left running. Only PCM bytes inside the ring are written, never code.
// Target: the station the radio is tuned to; after getting out, the last tuned station (the parked car).
// Other mono streams of the target (DJ / link speech) are overwritten with silence.
#include <math.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <string.h>
#include <stdio.h>
#include <time.h>
#include <unistd.h>
#include <ps5/kernel.h>
#include "../config.h"
#include "passthru.h"
#include "game.h"
#include "pcm_history.h"

// Game facts (runtime VAs; NOTES.md gives the function and instructions for each):
//   radio +0xF68 tuned station (data, hdump1), +0x1008 radio active (0x6C8BDE), +0xA20/+0xA28 pairs (0x491D6FF);
//   station +0x20..+0x38 track objects (data, hdump1); record +0x48 streaming slot (0x491DAF1);
//   slot stride 0x870 (0x493F15); pool u32 count +8 (0xEDA1D5), u32 stride +0xC (0xAD8266);
//   player +0x60 decoder, +0x68 s16 slot index (0xAD8470), +0x78 u16 channels (0xEF339B);
//   decoder +0x100 ring, +0x10C size, +0x134 header present, +0x138 header; header +4 write, +0xC base (0xB8AB13).
#define OBJ_VA     0xE0EC6C0ull       // (game fact: radio object pointer, 357 rip refs, e.g. 0x6A9F369)
#define SLOTS_VA   0xE179E00ull       // (game fact: streaming slots, [SLOTS_VA] + slot * 0x870, 0x493F15)
#define POOL_VA    0xE133F80ull       // (game fact: stream player pool base, 0xAD8257)
#define PLAYER_VT  0xA795598ull       // (game fact: stream player vtable, set at 0xAD8495)
#define PAUSE_VA   0xE0DB644ull       // (game probe: u32, 0 while playing, non-zero while the pause menu is open)
#define RUN_VA     0xE130E64ull       // (game probe: u32, bit 0x100000 set while the game runs, clear while paused)
#define QCAP       (48000 * 2)        // 2 s queue, frames

static pid_t g_pid;
static void (*g_log)(const char *fmt, ...);
static int16_t g_q[QCAP * 2];
static atomic_long g_rd, g_wr;        // frames, monotonic
static atomic_int g_flush, g_paused, g_active, g_state, g_ours, g_divert, g_tee, g_on, g_game, g_gpause, g_inveh;
static pthread_mutex_t g_qm = PTHREAD_MUTEX_INITIALIZER;   // pop() and pt_take() (two consumers)
#define TCAP 16384                    // tee ring, frames (~0.34 s)
static int16_t g_tq[TCAP * 2];
static long g_trd, g_twr;
static pthread_mutex_t g_tm = PTHREAD_MUTEX_INITIALIZER;
static _Atomic uint64_t g_only;
static long g_fed, g_under, g_commits;   // frames fed / frames of silence on underrun / chunks replaced

static int rd(uint64_t a, void *v, size_t n) { return kernel_proc_copyout(g_pid, (intptr_t)a, v, n); }
static uint64_t rq(uint64_t a) { uint64_t v = 0; rd(a, &v, 8); return v; }
static uint32_t rdw(uint64_t a) { uint32_t v = 0; rd(a, &v, 4); return v; }
static uint64_t now_ns(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1000000000ull + t.tv_nsec; }

// Auto level: our music is brought to the loudness of the game's stations (measured: -14 dBFS RMS as the game is given
// them; masters of commercial music run -8..-13), so the radio sits in the game's mix as its own stations do. A slow
// loudness estimate (3 s attack, 12 s release, mean square) sets a gain of 0..-12 dB that moves at most 2 dB a second:
// never a boost, no pumping within a song. pt_autolevel(0): as decoded (the manual trim, pt_gain, applies either way).
static atomic_int g_auto = 1;
static double g_al_ms = -1, g_al_db;   // the estimate (mean square, full scale 1), the gain in use (dB)
#define AL_TARGET_DB -14.0
void pt_autolevel(int on) { atomic_store(&g_auto, on); }
double pt_autolevel_db(void) { return g_al_db; }
void pt_push(const int16_t *pcm, int frames) {
    long w = atomic_load(&g_wr);
    double ss = 0;
    for (int i = 0; i < 2 * frames; i++) ss += (double)pcm[i] * pcm[i];
    double ms = frames > 0 ? ss / (2.0 * frames) / (32768.0 * 32768.0) : 0;
    if (g_al_ms < 0) g_al_ms = pow(10.0, AL_TARGET_DB / 10.0);
    double tc = ms > g_al_ms ? 3.0 : 12.0, a = exp(-(double)frames / (48000.0 * tc));
    if (ms > 1e-7) g_al_ms = g_al_ms * a + ms * (1 - a);   // (silence: not counted)
    double want = atomic_load(&g_auto) ? AL_TARGET_DB - 10.0 * log10(g_al_ms + 1e-12) : 0;
    if (want > 0) want = 0; if (want < -12) want = -12;
    double step = 2.0 * frames / 48000.0, g0 = g_al_db;
    g_al_db += want > g_al_db ? (want - g_al_db < step ? want - g_al_db : step) : -(g_al_db - want < step ? g_al_db - want : step);
    double ga = pow(10.0, g0 / 20.0), gb = pow(10.0, g_al_db / 20.0);   // across the chunk: no step
    for (int i = 0; i < frames; i++) {
        long k = (w + i) % QCAP; double g = ga + (gb - ga) * i / (frames > 0 ? frames : 1);
        int l = (int)lrint(pcm[2 * i] * g), r = (int)lrint(pcm[2 * i + 1] * g);
        g_q[2 * k] = (int16_t)(l > 32767 ? 32767 : l < -32768 ? -32768 : l); g_q[2 * k + 1] = (int16_t)(r > 32767 ? 32767 : r < -32768 ? -32768 : r);
    }
    atomic_store(&g_wr, w + frames);
}
long pt_buffered(void) { return atomic_load(&g_wr) - atomic_load(&g_rd); }
long pt_read_pos(void) { return atomic_load(&g_rd); }
void pt_flush(void) { atomic_store(&g_flush, 1); }
void pt_pause(int on) { atomic_store(&g_paused, on); }
int pt_active(void) { return atomic_load(&g_active); }
void pt_only(uint64_t st) { atomic_store(&g_only, st); }
int pt_state(void) { return atomic_load(&g_state); }
int pt_ours(void) { return atomic_load(&g_ours); }
int pt_radio_on(void) { return atomic_load(&g_on); }
int pt_paused(void) { return atomic_load(&g_paused); }
int pt_game_car(void) { return atomic_load(&g_game) && atomic_load(&g_inveh); }   // (headphones on foot play the station too)
int pt_in_vehicle(void) { return atomic_load(&g_inveh); }
int pt_game_paused(void) { return atomic_load(&g_gpause); }
static atomic_int g_dump;
void pt_dump(void) { atomic_store(&g_dump, 1); }
void pt_divert(int on) { atomic_store(&g_divert, on); }
static atomic_int g_tvmute;
void pt_tvmute(int on) { atomic_store(&g_tvmute, on); }
static _Atomic uint64_t g_mlist;          // the game's TV mute list (the Read hook in): mute by list, the rings untouched
void pt_mute_list(uint64_t addr) { atomic_store(&g_mlist, addr); }
void pt_tee(int on) {
    if (on == atomic_load(&g_tee)) return;
    pthread_mutex_lock(&g_tm);
    g_trd = g_twr;
    atomic_store(&g_tee, on);
    pthread_mutex_unlock(&g_tm);
}

// Diverted: the speaker service takes our queue (on foot); the game's rings get silence.
static void lv_add(int k, const int16_t *o, long n2);
long pt_take(int16_t *out, long frames) {
    if (!atomic_load(&g_divert) || atomic_load(&g_paused)) return 0;
    pthread_mutex_lock(&g_qm);
    if (atomic_exchange(&g_flush, 0)) atomic_store(&g_rd, atomic_load(&g_wr));
    long r = atomic_load(&g_rd), have = atomic_load(&g_wr) - r, n = frames < have ? frames : have;
    for (long i = 0; i < n; i++) { long k = (r + i) % QCAP; out[2 * i] = g_q[2 * k]; out[2 * i + 1] = g_q[2 * k + 1]; }
    atomic_store(&g_rd, r + n);
    if (n > 0) lv_add(0, out, 2 * n);   // (as decoded: the speaker service sets its own volume)
    pthread_mutex_unlock(&g_qm);
    return n;
}
long pt_tee_avail(void) {
    pthread_mutex_lock(&g_tm);
    long n = g_twr - g_trd;
    pthread_mutex_unlock(&g_tm);
    return n;
}
void pt_tee_keep(long frames) {   // drop all but the newest
    pthread_mutex_lock(&g_tm);
    if (g_twr - g_trd > frames) g_trd = g_twr - frames;
    pthread_mutex_unlock(&g_tm);
}
// The tee: a copy of what the game was given (the controller speaker in the car). Oldest dropped when full.
long pt_tee_take(int16_t *out, long frames) {
    pthread_mutex_lock(&g_tm);
    long have = g_twr - g_trd, n = frames < have ? frames : have;
    for (long i = 0; i < n; i++) { long k = (g_trd + i) % TCAP; out[2 * i] = g_tq[2 * k]; out[2 * i + 1] = g_tq[2 * k + 1]; }
    g_trd += n;
    pthread_mutex_unlock(&g_tm);
    return n;
}

// Levels (diagnostics: our music vs the game's stations as the game is given them): RMS and peak per 20 s, logged by
// pt_levels(). Our gain (pt_gain, Q15: 32768 = as decoded) scales our PCM before the game gets it.
static double g_lv_ss[2]; static long g_lv_n[2]; static int g_lv_pk[2];
static atomic_int g_gain = 32768;
void pt_gain(int q15) { atomic_store(&g_gain, q15 < 0 ? 0 : q15 > 32768 ? 32768 : q15); }
static void lv_add(int k, const int16_t *o, long n2) {
    for (long i = 0; i < n2; i++) { int v = o[i]; g_lv_ss[k] += (double)v * v; if (v < 0) v = -v; if (v > g_lv_pk[k]) g_lv_pk[k] = v; }
    g_lv_n[k] += n2;
}
void pt_levels(void) {
    static const char *nm[2] = { "ours", "game station" };
    for (int k = 0; k < 2; k++) if (g_lv_n[k] > 48000) {
        double rms = sqrt(g_lv_ss[k] / g_lv_n[k]) / 32768.0, pk = g_lv_pk[k] / 32768.0;
        if (g_log) g_log("level: %s %.1f dBFS RMS, peak %.1f dBFS (%.1f s; auto level %.1f dB, trim %.1f dB)", nm[k], rms > 0 ? 20 * log10(rms) : -99.0,
                         pk > 0 ? 20 * log10(pk) : -99.0, g_lv_n[k] / 96000.0, g_al_db, 20 * log10(atomic_load(&g_gain) / 32768.0 + 1e-9));
        g_lv_ss[k] = 0; g_lv_n[k] = 0; g_lv_pk[k] = 0;
    }
}
static void tee_push(const int16_t *o, long fr) {
    if (!atomic_load(&g_ours)) lv_add(1, o, fr * 2);
    pthread_mutex_lock(&g_tm);
    if (atomic_load(&g_tee)) {
        for (long i = 0; i < fr; i++) { long k = (g_twr + i) % TCAP; g_tq[2 * k] = o[2 * i]; g_tq[2 * k + 1] = o[2 * i + 1]; }
        g_twr += fr;
        if (g_twr - g_trd > TCAP) g_trd = g_twr - TCAP;
    }
    pthread_mutex_unlock(&g_tm);
}

// fill out[0..n) bytes from the queue (silence past what's queued)
static void pop(uint8_t *out, uint32_t n) {
    if (atomic_load(&g_divert)) { memset(out, 0, n); return; }   // the speaker service has the queue
    pthread_mutex_lock(&g_qm);
    if (atomic_exchange(&g_flush, 0)) atomic_store(&g_rd, atomic_load(&g_wr));
    long r = atomic_load(&g_rd), have = atomic_load(&g_wr) - r, fr = n / 4;
    g_fed += fr < have ? fr : have; g_under += fr > have ? fr - have : 0;
    int16_t *o = (int16_t *)out; int g = atomic_load(&g_gain);
    for (long i = 0; i < fr; i++) {
        if (i < have) { long k = (r + i) % QCAP; o[2 * i] = (int16_t)(g_q[2 * k] * g >> 15); o[2 * i + 1] = (int16_t)(g_q[2 * k + 1] * g >> 15); }
        else o[2 * i] = o[2 * i + 1] = 0;
    }
    if (have > 0) lv_add(0, o, 2 * (fr < have ? fr : have));
    atomic_store(&g_rd, r + (fr < have ? fr : have));
    pthread_mutex_unlock(&g_qm);
}

struct tgt { uint64_t key[3], d, pl, hdr, ring; uint32_t lw, lr, size; int16_t sidx; uint8_t ch;   // lr: play position seen
             uint64_t wt, rt;             // bytes committed / played since the decoder was found
             uint8_t fresh, mem, muted;   // fresh: just resolved; mem: in the controller's mix; muted: queue silenced
             uint64_t stn;                // its station: the owner is a track object, +0x78 its station (set at once)
             uint32_t nr, rmin, rmax, nw, wmin, wmax; uint64_t rt0, rt1;
             uint32_t hid_n, hid_late, hid_bad, lead_min; uint64_t t_res, t_check;
             long fifo_frames; };
#define NB 16            // streams followed by request: the radio's 8 slots, then up to 8 more of the tuned station's tracks
#define NT 24            // then up to 8 more players on those requests (a DJ over the music: a mono player of its own)
static struct tgt T[NT];
static struct pcm_history g_history[NT];
static uint8_t g_zero[RING];
static uint8_t g_pool[4096 * 0x300];

static uint64_t g_pool_t; static uint32_t g_pool_n, g_pool_at;   // the pool (1 MB, ~60 ms to read at once: a stall splices the
static void pool_read(uint64_t base, uint32_t cnt, uint32_t stride) {   // controller copy): an eighth a call, at most one call a
    uint64_t t = now_ns();                                               // pass (finders use what is there: up to ~8 passes old)
    if (t - g_pool_t < 1000000ull) return;
    g_pool_t = t; g_pool_n++;
    uint32_t step = (cnt + 7) / 8; if (g_pool_at >= cnt) g_pool_at = 0;
    uint32_t n = cnt - g_pool_at < step ? cnt - g_pool_at : step;
    if (!rd(base + (uint64_t)g_pool_at * stride, g_pool + (size_t)g_pool_at * stride, (size_t)n * stride)) g_pool_at += n;
}
static uint64_t g_pairs[16];   // robj+0xA20: own / rec x 8
static uint64_t g_recs[NB];   // the requests followed (resolved or not)
static uint64_t pend_key[NT], pend_t[NT]; static int pend_why[NT];   // diagnostics: a slot seen but not resolved yet
// 8..15: the tuned station's tracks that are not in the radio's slots: a track object's request is at +0x318 (as the
// radio's pairs: owner = the track, record = its request); the music is in the slots, the others (a DJ) are not
static uint64_t g_xown[8], g_xrec[8];
static uint64_t g_tuned;                  // the station the car stereo plays (0: none)
static int valid(struct tgt *g) {
    int16_t ps = -1; rd(g->pl + 0x68, &ps, 2);
    return ps == g->sidx && rq(g->pl + 0x60) == g->d && rq(g->d + 0x138) == g->hdr && rdw(g->d + 0x10c) == g->size;
}
static int ring_read(const struct tgt *g, uint32_t at, uint8_t *data, uint32_t n) {
    uint32_t a = n < g->size - at ? n : g->size - at;
    return rd(g->ring + at, data, a) || (n > a && rd(g->ring, data + a, n - a));
}
static int ring_write(const struct tgt *g, uint32_t at, const uint8_t *data, uint32_t n) {
    uint32_t a = n < g->size - at ? n : g->size - at;
    return kernel_proc_copyin(g_pid, data, (intptr_t)(g->ring + at), a) ||
           (n > a && kernel_proc_copyin(g_pid, data + a, (intptr_t)g->ring, n - a));
}
static int stream_start(int i) {
    struct tgt *g = &T[i];
    uint32_t pos[2];
    if (!valid(g) || rd(g->hdr, pos, sizeof pos) || pos[0] >= g->size || pos[1] >= g->size) {
        g->ring = 0;
        return -1;
    }
    g->lr = pos[0]; g->lw = pos[1];
    g->wt = (g->lw + g->size - g->lr) % g->size;
    g->fresh = 1; g->t_res = g->t_check = now_ns();
    g_history[i].first = g_history[i].end = 0;
    return 0;
}
static void extra_tracks(uint64_t robj) {
    uint64_t st = g_tuned, ta = st ? rq(st + 0x18) : 0, in[16];
    uint32_t nt = st ? rdw(st + 0x14) : 0, k = 0;
    for (int i = 0; i < 8; i++) in[i] = rq(robj + 0xA28 + 0x10ull * i);
    for (uint32_t j = 0; ta && j < nt && j < 256 && k < 8; j++) {
        uint64_t tr = rq(ta + 8ull * j), rec = tr ? rq(tr + 0x318) : 0;
        if (!rec) continue;
        int dup = 0; for (int i = 0; i < 8; i++) if (in[i] == rec) dup = 1;
        if (!dup) { g_xown[k] = tr; g_xrec[k] = rec; k++; }
    }
    for (; k < 8; k++) g_xown[k] = g_xrec[k] = 0;
}
static void resolve(uint64_t robj, int i, int *scanned) {
    struct tgt *g = &T[i];
    if (i == 0 && rd(robj + 0xA20, g_pairs, sizeof g_pairs)) return;
    uint64_t own = i < 8 ? g_pairs[2 * i] : g_xown[i - 8], rec = i < 8 ? g_pairs[2 * i + 1] : g_xrec[i - 8];
    g_recs[i] = own ? rec : 0;
    if (g->ring && own == g->key[0] && rec == g->key[1]) {
        uint64_t t = now_ns();
        if (t - g->t_check < 100000000ull) return;
        g->t_check = t;
        if (rq(rec + 0x48) == g->key[2] && valid(g)) return;
    }
    uint64_t slot = own && rec ? rq(rec + 0x48) : 0;
    memset(g, 0, sizeof *g);
    if (!slot) return;
    if (pend_key[i] != (own ^ rec ^ slot)) { pend_key[i] = own ^ rec ^ slot; pend_t[i] = now_ns(); pend_why[i] = 0; }
    #define FAIL(n) do { pend_why[i] = (n); return; } while (0)
    uint64_t slots = rq(SLOTS_VA), base = rq(POOL_VA);
    uint32_t cnt = rdw(POOL_VA + 8), stride = rdw(POOL_VA + 0xC);
    if (slot < slots || stride < 0x80 || stride > 0x300 || cnt > 4096) FAIL(1);
    long sidx = (long)((slot - slots) / 0x870);
    if (!*scanned) { pool_read(base, cnt, stride); *scanned = 1; }
    pend_why[i] = 7;   // (no player for the slot yet)
    { static uint64_t said[NB]; uint64_t tn = now_ns();   // stuck past 300 ms: why (once a second)
      if (tn - pend_t[i] > 300000000ull && tn - said[i] > 1000000000ull && g_log) {
          said[i] = tn; int m = 0; char b[400]; int bn = 0; b[0] = 0;
          for (uint32_t k = 0; k < cnt && bn < 380; k++) {
              uint8_t *p = g_pool + (size_t)k * stride; uint64_t vt; int16_t s16; memcpy(&vt, p, 8); memcpy(&s16, p + 0x68, 2);
              if (s16 != sidx) continue;
              m++; uint64_t pl = base + (uint64_t)k * stride, d = rq(pl + 0x60); int16_t ls = -1; rd(pl + 0x68, &ls, 2); uint16_t ch = 0; rd(pl + 0x78, &ch, 2);
              bn += snprintf(b + bn, sizeof b - bn, " [%u vt%s live sidx %d ch %u d %s act %u size %u]", k, vt == PLAYER_VT ? "ok" : "X", ls, ch,
                             d ? "set" : "0", d ? rdw(d + 0x134) : 0, d ? rdw(d + 0x10c) : 0);
          }
          g_log("passthru: slot %d waits %.0f ms for slot index %ld: %d players in the copy:%s", i, (tn - pend_t[i]) / 1e6, sidx, m, b);
      } }
    for (uint32_t k = 0; k < cnt; k++) {
        uint8_t *p = g_pool + (size_t)k * stride;
        uint64_t vt; int16_t s16; uint16_t ch;
        memcpy(&vt, p, 8); memcpy(&s16, p + 0x68, 2); memcpy(&ch, p + 0x78, 2);
        if (vt != PLAYER_VT || s16 != sidx || (ch != 1 && ch != 2)) continue;
        uint64_t pl = base + (uint64_t)k * stride, d = rq(pl + 0x60);
        uint32_t size = d ? rdw(d + 0x10c) : 0;
        if (!d) { pend_why[i] = 2; continue; }
        if (!rdw(d + 0x134)) { pend_why[i] = 3; continue; }
        if (!size || size > RING || size % (2u * ch)) { pend_why[i] = 4; continue; }
        uint64_t h = rq(d + 0x138), r = rq(d + 0x100);
        if (r < d || r > d + 0x400) { pend_why[i] = 5; continue; }
        if (!h || rdw(h + 0xc) != 0) { pend_why[i] = 6; continue; }
        g->key[0] = own; g->key[1] = rec; g->key[2] = slot;
        g->d = d; g->pl = pl; g->hdr = h; g->ring = r; g->size = size; g->sidx = (int16_t)sidx; g->ch = (uint8_t)ch;
        g->stn = rq(own + 0x78);
        if (stream_start(i)) continue;
        if (g_log) g_log("passthru: %s %d resolved %.0f ms after it appeared (last wait: %d), %s, play %u write %u ahead %u",
                         i < 8 ? "slot" : "station track", i, (now_ns() - pend_t[i]) / 1e6, pend_why[i], ch == 2 ? "stereo" : "mono", g->lr, g->lw, rdw(h + 8));
        return;
    }
}

#undef FAIL

static int owned_by(uint64_t st, uint64_t own) {
    if (!st || !own) return 0;
    for (int m = 0; m < 4; m++) if (rq(st + 0x20 + 8ull * m) == own) return 1;
    return 0;
}

// The DJ: a station's speech line (a type-2 track) plays on one of the game's RADIO_SPEECH_<n> slots, not through the
// radio's slot pairs. The table (game fact, built at 0x48C98F8; allocator 0x4CDC650): base [0xB1D4C00], u16 count
// [0xB1D4C08], 0x28 an entry: +8 u32 lease handle (0x1FFFF: free), +0x10 the slot, +0x20 the requester (the track's
// object: vtable 0xA316360, +0x10 vtable 0xA731468, +0x88 its station, +0xE8 its handle). [slot+0xB4] u16 = the
// players' slot index (+0x68). A player on a leased entry's index is that station's DJ: followed like the rest (muted
// with the TV, mixed to the controller when it is the tuned station's).
#define SPEECH_TAB  0xB1D4C00ull
#define SPEECH_REQ_VT 0xA316360ull
#define SPEECH_TRK_VT 0xA731468ull
struct speech { int16_t idx; uint32_t h; uint64_t stn; };
static uint8_t g_sp_tab[16 * 0x28]; static uint16_t g_sp_n; static uint64_t g_sp_base;
static int speech_read(struct speech *sp, int max) {
    static struct speech cv[16];
    static uint64_t slots[16], requesters[16];
    if (!g_sp_base) {
        uint64_t base = rq(SPEECH_TAB);
        uint16_t n;
        if (!base || rd(SPEECH_TAB + 8, &n, sizeof n) || !n || n > 16) return -1;
        g_sp_base = base; g_sp_n = n;
    }
    if (rd(g_sp_base, g_sp_tab, 0x28u * g_sp_n)) return -1;
    int k = 0;
    for (int i = 0; i < g_sp_n && k < max; i++) {
        uint8_t *e = g_sp_tab + 0x28 * i; uint32_t h; uint64_t slot, req;
        memcpy(&h, e + 8, 4); memcpy(&slot, e + 0x10, 8); memcpy(&req, e + 0x20, 8);
        if (h == 0x1FFFF || !slot) { cv[i].h = 0x1FFFF; continue; }
        if (slots[i] != slot) {
            if (rd(slot + 0xB4, &cv[i].idx, sizeof cv[i].idx)) continue;
            slots[i] = slot;
            cv[i].stn = 0;
        }
        if (cv[i].h != h || req != requesters[i]) cv[i].stn = 0;
        cv[i].h = h; requesters[i] = req;
        // The slot is already known to belong to radio speech. Mute it while the requester is
        // still being published, and check again before adding it to the tuned station's copy.
        if (!cv[i].stn && req && rq(req) == SPEECH_REQ_VT && rq(req + 0x10) == SPEECH_TRK_VT && rdw(req + 0xE8) == h)
            cv[i].stn = rq(req + 0x88);
        sp[k++] = cv[i];
    }
    return k;
}
static void speech_scan(int *scanned) {
    static struct speech last[8]; static int last_n;
    struct speech sp[8]; int n = speech_read(sp, 8);
    if (n < 0) return;
    int changed = n != last_n;
    for (int i = 0; i < n; i++) if (last[i].h != sp[i].h || last[i].idx != sp[i].idx) changed = 1;
    memcpy(last, sp, n * sizeof *sp); last_n = n;
    unsigned found = 0;
    for (int v = NB; v < NT; v++) {
        struct tgt *g = &T[v]; if (!g->ring) continue;
        int i = 0;
        while (i < n && (sp[i].idx != g->sidx || sp[i].h != (uint32_t)g->key[1])) i++;
        if (i == n) { if (g_log) g_log("passthru: DJ stream %d done", v); g->ring = 0; continue; }
        found |= 1u << i;
        g->stn = sp[i].stn;
        g->mem = g_tuned && g->stn == g_tuned;
    }
    static uint64_t t_last, t_chg; uint64_t t = now_ns();
    if (changed) t_chg = t;
    // Sweep one slice per fast pass while a new lease is waiting for its player. After that,
    // keep looking at a lower rate while a relevant lease lives (it can be reused without changing handles).
    unsigned missing = ((1u << n) - 1) & ~found;
    if (!missing) return;
    if (t - t_chg >= 250000000ull) {
        if (t - t_last < 25000000ull) return;
        for (int i = 0; i < n; i++)
            if (sp[i].stn && sp[i].stn != g_tuned && !atomic_load(&g_tvmute)) missing &= ~(1u << i);
        if (!missing) return;
    }
    t_last = t;
    if (changed && g_log) {   // every lease change, raw (whether a DJ line passes the checks)
        uint64_t b = rq(SPEECH_TAB); uint16_t ne = 0; rd(SPEECH_TAB + 8, &ne, 2);
        for (int i = 0; b && i < ne && i < 8; i++) {
            uint64_t e = b + 0x28ull * i, req = rq(e + 0x20); uint32_t h = rdw(e + 8);
            if (h == 0x1FFFF) continue;
            g_log("passthru: speech %d leased: handle %x, requester %lx vt %lx/%lx, its handle %x, station %lx (tuned %lx)", i, h,
                  (unsigned long)req, (unsigned long)(req ? rq(req) : 0), (unsigned long)(req ? rq(req + 0x10) : 0), req ? rdw(req + 0xE8) : 0,
                  (unsigned long)(req ? rq(req + 0x88) : 0), (unsigned long)g_tuned);
        }
    }
    uint64_t base = rq(POOL_VA);
    uint32_t cnt = rdw(POOL_VA + 8), stride = rdw(POOL_VA + 0xC);
    if (!base || cnt > 4096 || stride < 0x80 || stride > 0x300) return;
    if (!*scanned) { pool_read(base, cnt, stride); *scanned = 1; }
    for (uint32_t k = 0; k < cnt && missing; k++) {
        uint8_t *p = g_pool + (size_t)k * stride;
        uint64_t vt, d; uint16_t ch; int16_t s16;
        memcpy(&vt, p, 8); memcpy(&d, p + 0x60, 8); memcpy(&s16, p + 0x68, 2); memcpy(&ch, p + 0x78, 2);
        if (vt != PLAYER_VT || !d || (ch != 1 && ch != 2)) continue;
        int e = -1; for (int i = 0; i < n && e < 0; i++) if ((missing & (1u << i)) && sp[i].idx == s16) e = i;
        if (e < 0) continue;
        uint64_t pl = base + (uint64_t)k * stride; int dup = 0, fr = -1;
        for (int i = 0; i < NT; i++) { if (T[i].ring && T[i].pl == pl) dup = 1; if (i >= NB && !T[i].ring && fr < 0) fr = i; }
        if (dup || fr < 0) continue;
        uint32_t size = rdw(d + 0x10c); uint64_t h = rq(d + 0x138), r = rq(d + 0x100);
        if (!rdw(d + 0x134) || !size || size > RING || size % (2u * ch) || r < d || r > d + 0x400 || !h || rdw(h + 0xc) != 0) continue;
        struct tgt *g = &T[fr]; memset(g, 0, sizeof *g);
        g->key[0] = 0; g->key[1] = sp[e].h; g->key[2] = pl;
        g->d = d; g->pl = pl; g->hdr = h; g->ring = r; g->size = size; g->sidx = s16; g->ch = (uint8_t)ch;
        g->stn = sp[e].stn;
        if (stream_start(fr)) continue;
        missing &= ~(1u << e);
        if (g_log) g_log("passthru: DJ stream %d: slot %d, %s, ring %u B, station %lx%s", fr, s16, ch == 2 ? "stereo" : "mono", size,
                         (unsigned long)sp[e].stn, sp[e].stn == g_tuned ? " (tuned)" : "");
    }
}
static void speech_log(void) {   // once: the table (verifies the addresses)
    uint64_t base = rq(SPEECH_TAB); uint16_t n = 0; rd(SPEECH_TAB + 8, &n, 2);
    if (g_log) g_log("passthru: radio speech table %lx, %u entries", (unsigned long)base, n);
    for (int i = 0; base && i < n && i < 8; i++) {
        uint64_t e = base + 0x28ull * i, slot = rq(e + 0x10); uint16_t idx = 0; rd(slot + 0xB4, &idx, 2);
        if (g_log) g_log("passthru:   speech %d: slot %lx (vtable %lx) index %u, handle %x", i, (unsigned long)slot, (unsigned long)rq(slot), idx, rdw(e + 8));
    }
}
// The controller's mix: every stream the car stereo plays (music, a DJ over it, the next clip fading in), each played
// chunk into a FIFO of its own; the master (the tee's stream, else the one that played last) sets the pace: each frame it
// plays goes out with what the others played meanwhile mixed in (their steps come in the same mixer ticks, 5.3 ms).
#define FCAP 8192
static int16_t g_fifo[NT][FCAP * 2];
static int g_master = -1;
static void fifo_put(int i, const int16_t *s, long fr, int ch) {
    long *frames = &T[i].fifo_frames;
    if (fr > FCAP) { s += (fr - FCAP) * ch; fr = FCAP; }
    if (*frames + fr > FCAP) { long d = *frames + fr - FCAP; memmove(g_fifo[i], g_fifo[i] + 2 * d, (size_t)(*frames - d) * 4); *frames -= d; }
    int16_t *o = g_fifo[i] + 2 * *frames;
    for (long k = 0; k < fr; k++) { o[2 * k] = s[ch * k]; o[2 * k + 1] = s[ch * k + ch - 1]; }
    *frames += fr;
}
// diagnostics ("pcap"): 10 s of the tee before the mix (the master stream alone) and after it, two WAVs
#define PC_FR (48000 * 10)
static int16_t g_pc[2][PC_FR * 2]; static long g_pcn = -1; static atomic_int g_pc_req; static uint32_t g_pc_sw, g_pc_mem, g_pc_trim;
void pt_pcap(void) { atomic_store(&g_pc_req, 1); }
static void pc_wav(const char *fn, const int16_t *b) {
    FILE *f = fopen(fn, "wb"); if (!f) return;
    uint32_t db = PC_FR * 4, v; uint16_t w;
    fwrite("RIFF", 1, 4, f); v = 36 + db; fwrite(&v, 4, 1, f); fwrite("WAVEfmt ", 1, 8, f); v = 16; fwrite(&v, 4, 1, f);
    w = 1; fwrite(&w, 2, 1, f); w = 2; fwrite(&w, 2, 1, f); v = 48000; fwrite(&v, 4, 1, f); v = 48000 * 4; fwrite(&v, 4, 1, f);
    w = 4; fwrite(&w, 2, 1, f); w = 16; fwrite(&w, 2, 1, f); fwrite("data", 1, 4, f); fwrite(&db, 4, 1, f);
    fwrite(b, 4, PC_FR, f); fclose(f);
}
static void mix_out(int ti) {
    int m = ti >= 0 && T[ti].ring ? ti : g_master >= 0 && T[g_master].ring && (T[g_master].mem || g_master == ti) ? g_master : -1;
    if (m < 0) for (int i = 0; i < NT && m < 0; i++) if (T[i].ring && T[i].mem && T[i].fifo_frames) m = i;
    g_master = m;
    for (int i = 0; i < NT; i++) if (!T[i].ring || (i != m && !T[i].mem)) T[i].fifo_frames = 0;
    if (m < 0 || !T[m].fifo_frames) return;
    long k = T[m].fifo_frames;
    static int16_t out[FCAP * 2];
    for (long f = 0; f < 2 * k; f++) out[f] = g_fifo[m][f];
    static int last_m = -1;
    if (atomic_exchange(&g_pc_req, 0)) { g_pcn = 0; g_pc_sw = g_pc_mem = g_pc_trim = 0; if (g_log) g_log("passthru: pcap (10 s)"); }
    if (g_pcn >= 0) {
        if (m != last_m) g_pc_sw++;
        for (int i = 0; i < NT; i++) if (i != m && T[i].ring && T[i].mem && T[i].fifo_frames) { g_pc_mem++; break; }
        long c = k < PC_FR - g_pcn ? k : PC_FR - g_pcn; memcpy(g_pc[0] + 2 * g_pcn, out, (size_t)c * 4);
    }
    last_m = m;
    for (int i = 0; i < NT; i++) {
        if (i == m || !T[i].fifo_frames) continue;
        long t = T[i].fifo_frames < k ? T[i].fifo_frames : k;
        for (long f = 0; f < 2 * t; f++) { int v = out[f] + g_fifo[i][f]; out[f] = (int16_t)(v > 32767 ? 32767 : v < -32768 ? -32768 : v); }
        long left = T[i].fifo_frames - t;
        if (left > 512) { t += left - 512; left = 512; if (g_pcn >= 0) g_pc_trim++; }   // ahead of the master (a tick early): keep at most 512
        memmove(g_fifo[i], g_fifo[i] + 2 * t, (size_t)left * 4); T[i].fifo_frames = left;
    }
    T[m].fifo_frames = 0;
    if (g_pcn >= 0) {
        long c = k < PC_FR - g_pcn ? k : PC_FR - g_pcn; memcpy(g_pc[1] + 2 * g_pcn, out, (size_t)c * 4); g_pcn += c;
        if (g_pcn >= PC_FR) {
            pc_wav(DATA_DIR "/pc_master.wav", g_pc[0]); pc_wav(DATA_DIR "/pc_mix.wav", g_pc[1]);
            if (g_log) g_log("passthru: pcap written: master switches %u, ticks with another stream mixed %u, trims %u", g_pc_sw, g_pc_mem, g_pc_trim);
            g_pcn = -1;
        }
    }
    tee_push(out, k);
}

// diagnostics ("voices <s>"): every active stream player of the game's pool, logged when it first plays (radio slots or not)
static atomic_int g_watch_s;
void pt_watch(int secs) { atomic_store(&g_watch_s, secs); }
static uint64_t g_orph_until;   // "voices" also turns the untracked-voice log on for its seconds
static void watch_tick(uint64_t t) {
    static uint64_t until, last; static uint32_t lp[4096]; static uint8_t seen[4096]; static int on;
    int w = atomic_exchange(&g_watch_s, 0);
    if (w > 0) g_orph_until = t + (uint64_t)w * 1000000000ull;
    if (w > 0) { until = t + (uint64_t)w * 1000000000ull; on = 1; memset(seen, 0, sizeof seen); memset(lp, 0xFF, sizeof lp);
                 if (g_log) g_log("voices: watching %d s", w); }
    if (!on) return;
    if (t > until) { on = 0; if (g_log) g_log("voices: done"); return; }
    if (t - last < 50000000ull) return;
    last = t;
    uint64_t base = rq(POOL_VA), slots = rq(SLOTS_VA);
    uint32_t cnt = rdw(POOL_VA + 8), stride = rdw(POOL_VA + 0xC);
    if (!base || cnt > 4096 || stride < 0x80 || stride > 0x300) return;
    rd(base, g_pool, (size_t)cnt * stride);
    for (uint32_t k = 0; k < cnt; k++) {
        uint8_t *p = g_pool + (size_t)k * stride;
        uint64_t vt, d; int16_t sidx; uint16_t ch;
        memcpy(&vt, p, 8); memcpy(&d, p + 0x60, 8); memcpy(&sidx, p + 0x68, 2); memcpy(&ch, p + 0x78, 2);
        if (vt != PLAYER_VT || !d) continue;
        uint64_t h = rq(d + 0x138);
        uint32_t r = h ? rdw(h) : 0, size = rdw(d + 0x10c);
        static uint64_t sd[4096];   // a player is reused: a new decoder / slot logs again
        uint64_t key = d ^ ((uint64_t)(uint16_t)sidx << 48) ^ size;
        if (sd[k] != key) { sd[k] = key; seen[k] = 0; }
        if (lp[k] != 0xFFFFFFFFu && r != lp[k] && !seen[k]) {
            seen[k] = 1;
            int radio = -1; uint64_t pl = base + (uint64_t)k * stride;
            for (int i = 0; i < NT; i++) if (T[i].ring && T[i].pl == pl) radio = i;
            uint64_t sl = slots + (uint64_t)sidx * 0x870, q[8]; rd(sl, q, sizeof q);
            if (g_log) g_log("voices: player %u plays: slot %d, %u ch, ring %u B, radio stream %d; slot %lx: %lx %lx %lx %lx %lx %lx %lx %lx",
                             k, sidx, ch, size, radio, (unsigned long)sl, (unsigned long)q[0], (unsigned long)q[1], (unsigned long)q[2],
                             (unsigned long)q[3], (unsigned long)q[4], (unsigned long)q[5], (unsigned long)q[6], (unsigned long)q[7]);
            // a radio-sized stream we don't follow: where does it point? (the tuned station, its tracks / recs, the radio)
            uint32_t rsz = 0; for (int i = 0; i < NT && !rsz; i++) if (T[i].ring) rsz = T[i].size;
            if (radio < 0 && rsz && size == rsz && g_log) {
                uint64_t robj = rq(OBJ_VA), st = g_tuned, ta = st ? rq(st + 0x18) : 0; uint32_t nt = st ? rdw(st + 0x14) : 0;
                uint64_t ref[40]; const char *rn[40]; int nr = 0;
                ref[nr] = robj; rn[nr++] = "radio"; ref[nr] = st; rn[nr++] = "station";
                for (uint32_t j = 0; ta && j < nt && nr < 38; j++) { uint64_t t2 = rq(ta + 8ull * j); if (t2) { ref[nr] = t2; rn[nr++] = "track"; uint64_t rc = rq(t2 + 0x318); if (rc) { ref[nr] = rc; rn[nr++] = "rec"; } } }
                static uint64_t o[0x80]; uint64_t obs[3] = { pl, d, sl }; const char *on[3] = { "player", "decoder", "slot" };
                for (int b2 = 0; b2 < 3; b2++) {
                    rd(obs[b2], o, sizeof o); char hit[300]; int hn = 0; hit[0] = 0;
                    for (int j = 0; j < 0x80 && hn < 280; j++) for (int r2 = 0; r2 < nr; r2++) if (o[j] && o[j] == ref[r2]) hn += snprintf(hit + hn, sizeof hit - hn, " +%x=%s", j * 8, rn[r2]);
                    g_log("voices:   %s %lx refs:%s", on[b2], (unsigned long)obs[b2], hn ? hit : " none");
                    for (int j = 0; j < 0x40; j += 4) g_log("voices:   %s +%03x: %016lx %016lx %016lx %016lx", on[b2], j * 8, (unsigned long)o[j], (unsigned long)o[j + 1], (unsigned long)o[j + 2], (unsigned long)o[j + 3]);
                }
            }
        }
        lp[k] = r;
    }
}


// Players outside our table that play while the car's TV is muted: logged once each (slot), with where the tuned
// station keeps them if anywhere (its whole track list, any type), to find a DJ / voice the table misses.
static void orphans(void) {
    static uint32_t lp[4096]; static int16_t said[4096]; static int init, n_said; static uint64_t t0, win;
    uint64_t now = now_ns();
    if (!init) { memset(lp, 0xFF, sizeof lp); memset(said, 0xFF, sizeof said); init = 1; t0 = win = now; }
    if (now - win > 10000000000ull) { win = now; n_said = 0; }
    uint32_t rsz = 0; for (int i = 0; i < NT && !rsz; i++) if (T[i].ring) rsz = T[i].size;   // the radio's ring size
    uint64_t base = rq(POOL_VA), slots = rq(SLOTS_VA), st = g_tuned;
    uint32_t cnt = rdw(POOL_VA + 8), stride = rdw(POOL_VA + 0xC);
    if (!base || !slots || cnt > 4096 || stride < 0x80 || stride > 0x300) return;
    rd(base, g_pool, (size_t)cnt * stride);
    for (uint32_t k = 0; k < cnt; k++) {
        uint8_t *p = g_pool + (size_t)k * stride;
        uint64_t vt, d; int16_t sidx; uint16_t ch;
        memcpy(&vt, p, 8); memcpy(&d, p + 0x60, 8); memcpy(&sidx, p + 0x68, 2); memcpy(&ch, p + 0x78, 2);
        if (vt != PLAYER_VT || !d || (ch != 1 && ch != 2)) { lp[k] = 0xFFFFFFFFu; continue; }
        uint64_t h = rq(d + 0x138); uint32_t r = h ? rdw(h) : 0;
        int moved = lp[k] != 0xFFFFFFFFu && r != lp[k]; lp[k] = r;
        if (!moved || said[k] == sidx) continue;
        said[k] = sidx;
        if (now - t0 < 3000000000ull || !rsz || rdw(d + 0x10c) != rsz || n_said >= 20) continue;   // new ones, radio-sized, 20 / 10 s
        uint64_t pl = base + (uint64_t)k * stride; int ours = 0;
        for (int i = 0; i < NT; i++) if (T[i].ring && T[i].pl == pl) ours = 1;
        if (ours) continue;
        n_said++;
        uint64_t slot = slots + (uint64_t)sidx * 0x870, ta = st ? rq(st + 0x18) : 0; uint32_t nt = st ? rdw(st + 0x14) : 0;
        int at = -1; uint64_t tr = 0;
        for (uint32_t j = 0; ta && j < nt && j < 256 && at < 0; j++) {
            uint64_t t = rq(ta + 8ull * j), rec = t ? rq(t + 0x318) : 0;
            if (rec && rq(rec + 0x48) == slot) { at = (int)j; tr = t; }
        }
        if (g_log) {
            if (at >= 0) g_log("passthru: untracked voice: player %u slot %d, %u ch - the tuned station's track %d of %u (type %x, owner %lx)",
                               k, sidx, ch, at, nt, rdw(tr + 0x90) & 0x1F, (unsigned long)rq(tr + 0x78));
            else g_log("passthru: untracked voice: player %u slot %d, %u ch - not in the tuned station's %u tracks", k, sidx, ch, nt);
        }
    }
}
static void *thread(void *arg) {
    static uint8_t buf[RING];
    uint64_t last_fast = 0, robj_c = 0;
    uint64_t last_res = 0, station = atomic_load(&g_only), last_hb = now_ns();   // ours from the start (on foot before any car)
    int primary = -1, gp = -1;   // gp: the stereo stream of a game station the car plays (read, never written)
    static uint64_t lp_prev, lp_max, missing_pcm; static uint32_t lp_slow;   // loop stalls (> 12 ms between passes)
    for (;;) {
        uint64_t t = now_ns();
        if (lp_prev) { uint64_t gap = t - lp_prev; if (gap > lp_max) lp_max = gap; if (gap > 12000000ull) lp_slow++; }
        lp_prev = t;
        uint64_t ts0 = now_ns();
        if (t - last_res > 100000000ull) {                       // 10x a second: follow the chain
            last_res = t;
            int gz = rdw(PAUSE_VA) && !(rdw(RUN_VA) & 0x100000);   // both agree: the pause menu, not the phone
            if (gz != atomic_load(&g_gpause) && g_log) g_log("passthru: game %s", gz ? "paused" : "running");
            atomic_store(&g_gpause, gz);
            uint64_t robj = rq(OBJ_VA);
            int scanned = 0;
            if (robj) {
                uint8_t on = 0; rd(robj + 0x1008, &on, 1);
                uint64_t cur = rq(robj + 0xF68);
                if (on != atomic_load(&g_on) && g_log) g_log("passthru: radio %s, tuned 0x%lx", on ? "on" : "off", (unsigned long)cur);
                atomic_store(&g_on, on);
                uint8_t iv = 0; rd(robj + 0x1007, &iv, 1);   // (game fact: bit 0 = the player is in the radio object's vehicle)
                if ((iv & 1) != atomic_load(&g_inveh) && g_log) g_log("passthru: %s", iv & 1 ? "in a vehicle" : "on foot");
                atomic_store(&g_inveh, iv & 1);
                uint64_t only = atomic_load(&g_only);
                if (only && on && cur && cur != only) station = 0;   // tuned to another station (cur 0 = leaving the car: keep it)
                if (on && cur && cur != station && (!only || cur == only)) { station = cur; if (g_log) g_log("passthru: station 0x%lx", (unsigned long)cur); }
                g_tuned = on ? cur : 0;
                extra_tracks(robj);
                for (int i = 0; i < NB; i++) resolve(robj, i, &scanned);
                { static int once; if (!once) { once = 1; speech_log(); } }
                speech_scan(&scanned);
                uint64_t gst = on && cur && only && cur != only ? cur : 0;   // tuned to one of the game's stations
                if (g_tuned && atomic_load(&g_tvmute) && now_ns() < g_orph_until) orphans();   // on request only: it reads the whole pool
                for (int i = 0; i < NT; i++) if (T[i].ring) { if (i < NB) T[i].stn = rq(T[i].key[0] + 0x78); T[i].mem = g_tuned && T[i].stn == g_tuned; }
                robj_c = robj;
                if (gp < 0 || !gst || !T[gp].ring || T[gp].stn != gst) {   // (the station link: at once; owned_by: 0.1..0.25 s late)
                    int ng = -1;
                    for (int i = 0; gst && i < NT && ng < 0; i++) if (T[i].ring && T[i].ch == 2 && T[i].stn == gst) ng = i;
                    if (ng != gp && g_log) g_log("passthru: game station stream %d", ng);
                    gp = ng;
                }
                int any = gp >= 0;                                  // (or only a mono one: talk without music)
                for (int i = 0; gst && !any && i < NT; i++) if (T[i].ring && T[i].stn == gst) any = 1;
                atomic_store(&g_game, any);
                // primary = a stereo pair of the target station; keep the current one while it lasts
                // else a mono one (out of the car the parked car plays the station as a mono 3D sound): music mixed down
                if (primary < 0 || !T[primary].ring || T[primary].ch != 2 || !owned_by(station, T[primary].key[0])) {
                    int np = -1, mono = -1;
                    for (int i = 0; i < NB && np < 0; i++)
                        if (T[i].ring && owned_by(station, T[i].key[0])) { if (T[i].ch == 2) np = i; else if (mono < 0) mono = i; }
                    if (np < 0) {
                        if (primary >= 0 && T[primary].ring && T[primary].ch == 1 && owned_by(station, T[primary].key[0])) np = primary;
                        else np = mono;
                    }
                    if (np != primary && g_log) g_log("passthru: stream %d (slot %d, %s)", np, np >= 0 ? T[np].sidx : -1,
                                                      np < 0 ? "none" : T[np].ch == 2 ? "stereo" : "mono");
                    primary = np;
                }
            } else { primary = -1; robj_c = 0; }
            atomic_store(&g_active, primary >= 0);
            atomic_store(&g_state, primary < 0 ? 0 : T[primary].ch == 2 ? 2 : 1);
            atomic_store(&g_ours, station != 0);
        }
        if (atomic_exchange(&g_dump, 0) && g_log) {
            uint64_t robj = rq(OBJ_VA), cur = robj ? rq(robj + 0xF68) : 0;
            for (int i = 0; robj && i < 8; i++) {              // where a track object keeps its request (rec)
                uint64_t own = rq(robj + 0xA20 + 0x10ull * i), rec = rq(robj + 0xA28 + 0x10ull * i);
                if (!own || !rec) continue;
                static uint64_t o[0x80]; rd(own, o, sizeof o);
                char at[200]; int k = 0; at[0] = 0;
                for (int j = 0; j < 0x80 && k < 180; j++) if (o[j] == rec || o[j] == rq(rec + 0x48)) k += snprintf(at + k, sizeof at - k, " +%x%s", j * 8, o[j] == rec ? "=rec" : "=slot");
                g_log("  radio %d: track %lx rec %lx slot %lx; in the track:%s", i, (unsigned long)own, (unsigned long)rec, (unsigned long)rq(rec + 0x48), at);
            }
            for (int i = 0; i < NT; i++) {                      // the playing objects of one stream: player, decoder (raw)
                if (!T[i].ring || T[i].ch != 2) continue;
                static uint64_t o[0x60];
                const char *nm[2] = {"player", "decoder"}; uint64_t ob[2] = {T[i].pl, T[i].d};
                for (int b2 = 0; b2 < 2; b2++) {
                    rd(ob[b2], o, sizeof o);
                    for (int j = 0; j < 0x60; j += 4)
                        g_log("  %d %s %lx +%03x: %016lx %016lx %016lx %016lx", i, nm[b2], (unsigned long)ob[b2], j * 8,
                              (unsigned long)o[j], (unsigned long)o[j + 1], (unsigned long)o[j + 2], (unsigned long)o[j + 3]);
                }
                break;
            }
            uint32_t nt = cur ? rdw(cur + 0x14) : 0; uint64_t ta = cur ? rq(cur + 0x18) : 0;
            for (uint32_t j = 0; ta && j < nt && j < 16; j++) {
                uint64_t tr = rq(ta + 8ull * j); static uint64_t o[0x80]; if (!tr) continue; rd(tr, o, sizeof o);
                g_log("  track %u: %lx type %x state %u stn %lx  +200..: %lx %lx %lx %lx %lx %lx %lx %lx", j, (unsigned long)tr, rdw(tr + 0x90) & 0x1F, rdw(tr + 0x54),
                      (unsigned long)o[0x78 / 8], (unsigned long)o[0x40], (unsigned long)o[0x41], (unsigned long)o[0x42], (unsigned long)o[0x43], (unsigned long)o[0x44], (unsigned long)o[0x45], (unsigned long)o[0x46], (unsigned long)o[0x47]);
            }
            g_log("streams: tuned %lx, ours %lx, primary %d, game %d, tee %d", (unsigned long)cur, (unsigned long)station, primary, gp, atomic_load(&g_tee));
            for (int i = 0; i < NT; i++) {
                struct tgt *g = &T[i];
                if (!g->ring) { g_log("  %d: -", i); continue; }
                uint32_t r = rdw(g->hdr), w = rdw(g->hdr + 4), b = rdw(g->hdr + 8);
                double span = g->nr > 1 ? (g->rt1 - g->rt0) / 1e6 / (g->nr - 1) : 0;
                g_log("  %d: owner +0x78 %lx, +0x90 type %x state %u", i, (unsigned long)rq(g->key[0] + 0x78), rdw(g->key[0] + 0x90) & 0x1F, rdw(g->key[0] + 0x54));
                g_log("  %d: %s slot %d owner %lx (tuned %d ours %d) play %u write %u ahead %u B = %.1f ms (hdr+8 %u); "
                      "play steps %u (%u..%u B, every %.2f ms), commits %u (%u..%u B)", i, g->ch == 2 ? "stereo" : "mono", g->sidx,
                      (unsigned long)g->key[0], cur && owned_by(cur, g->key[0]), station && owned_by(station, g->key[0]), r, w,
                      (w + g->size - r) % g->size, (w + g->size - r) % g->size / (g->ch * 2.0) / 48.0, b,
                      g->nr, g->rmin, g->rmax, span, g->nw, g->wmin, g->wmax);
                g->nr = g->rmin = g->rmax = g->nw = g->wmin = g->wmax = 0;
            }
        }
        if (t - last_hb > 30000000000ull && g_log) {
            last_hb = t;
            for (int i = 0; i < NT; i++) if (T[i].hid_n || T[i].hid_bad) {
                g_log("passthru: TV mute, stream %d: %u chunks zeroed, %u late (the TV had begun them), %u skipped, least lead %.1f ms",
                      i, T[i].hid_n, T[i].hid_late, T[i].hid_bad, T[i].lead_min / (T[i].ch * 2.0) / 48.0);
                T[i].hid_n = T[i].hid_late = T[i].hid_bad = T[i].lead_min = 0;
            }
            g_log("passthru: loop: longest gap %.1f ms, %u over 12 ms, pool reads %u", lp_max / 1e6, lp_slow, g_pool_n); lp_max = 0; lp_slow = 0; g_pool_n = 0;
            if (missing_pcm) { g_log("passthru: controller copy missing %.1f ms of PCM", missing_pcm / 48.0); missing_pcm = 0; }
            g_log("passthru: stream %d, %ld chunks, fed %.1f s, silence %.1f s, queued %.2f s%s", primary, g_commits,
                  g_fed / 48000.0, g_under / 48000.0, pt_buffered() / 48000.0, atomic_load(&g_paused) ? ", paused" : "");
        }
        uint64_t ts1 = now_ns();
        if (robj_c && t - last_fast > 5000000ull) {             // 200x a second: a new stream (a new clip) found fast
            last_fast = t;
            int scanned = 0;
            for (int i = 0; i < NB; i++) resolve(robj_c, i, &scanned);   // (the station's extra tracks: in the 10 Hz pass)
            speech_scan(&scanned);
        }
        uint64_t ml = atomic_load(&g_mlist);
        int mute = atomic_load(&g_tvmute), hooked = 0;
        uint64_t want[GAME_MUTE_DECODERS] = {0};
        if (ml) {
            static uint64_t last[GAME_MUTE_DECODERS], last_ml;
            int k = 0;
            // Mute the tuned and new (unlinked) streams first. The rest can use ring muting.
            for (int pass = 0; mute && pass < 3; pass++)
                for (int i = 0; i < NT && k < GAME_MUTE_DECODERS; i++) {
                    if (!T[i].ring) continue;
                    int cls = T[i].stn == g_tuned && i >= NB ? 0 : (!T[i].stn || T[i].stn == g_tuned) ? 1 : 2;
                    if (cls != pass) continue;
                    int j = 0; while (j < k && want[j] != T[i].d) j++;
                    if (j == k) want[k++] = T[i].d;
                }
            hooked = ml == last_ml && !memcmp(want, last, sizeof want);
            if (!hooked && !game_mute_write(want)) {
                memcpy(last, want, sizeof want);
                hooked = 1;
            }
            // A failed update may have changed part of the list.
            last_ml = hooked ? ml : 0;
        }
        uint64_t ts2 = now_ns();
        int ti = (primary >= 0 && T[primary].ch == 2 && station) ? primary : gp;
        uint32_t play[NT];
        for (int i = 0; i < NT; i++) {
            struct tgt *g = &T[i];
            play[i] = g->lr;
            if (!g->ring) continue;
            uint32_t pos[2];
            if (rd(g->hdr, pos, sizeof pos)) continue;
            uint32_t r = pos[0], w = pos[1], frame = g->ch * 2;
            if (r >= g->size || w >= g->size || r % frame || w % frame) {
                g->ring = 0;
                if (i < NB) pend_key[i] = 0;
                continue;
            }
            uint32_t n = (w + g->size - g->lw) % g->size;
            uint32_t passed = (r + g->size - g->lr) % g->size;
            uint32_t queued = (w + g->size - r) % g->size;
            uint64_t played = g->rt + passed;
            if (played > g->wt + n) {   // the decoder reset underneath us
                g->ring = 0;
                continue;
            }
            int hide = mute;
            if (mute && hooked) for (int k = 0; k < GAME_MUTE_DECODERS; k++) if (want[k] == g->d) { hide = 0; break; }
            if (!hide) g->muted = 0;
            int mine = n && n <= g->size / 2 && !atomic_load(&g_paused) &&
                       (i == primary || (g->ch == 1 && !(n & 3) && owned_by(station, g->key[0])));
            int silence = hide && (n || (!g->muted && queued));
            int recheck = i >= NB && t >= g->t_check + 100000000ull;
            if ((mine || silence || recheck) && !valid(g)) {
                g->ring = 0;
                if (silence) g->hid_bad++;
                continue;
            }
            if (mine || silence || recheck) g->t_check = now_ns();

            // Keep commits in a longer history. In the game's ring the next commit can overwrite
            // bytes the mixer just played before this pass has copied them.
            if (g->fresh) {
                g->fresh = 0;
                g->mem = g_tuned && g->stn == g_tuned;
                uint32_t q = (uint32_t)g->wt;
                uint32_t lost = q + n > g->size ? q + n - g->size : 0;
                if (q > lost && !ring_read(g, (g->lr + lost) % g->size, buf, q - lost))
                    pcm_remember(&g_history[i], lost, buf, q - lost);
            }
            if (n) {
                g->nw++; if (!g->wmin || n < g->wmin) g->wmin = n; if (n > g->wmax) g->wmax = n;
                if (mine && (i == primary || !hide)) {
                    if (i == primary && g->ch == 2) { pop(buf, n); g_commits++; }
                    else if (i == primary) {
                        static int16_t st2[RING];
                        pop((uint8_t *)st2, 2 * n); g_commits++;
                        int16_t *o = (int16_t *)buf;
                        for (uint32_t k = 0; k < n / 2; k++) o[k] = (int16_t)(((int32_t)st2[2 * k] + st2[2 * k + 1]) / 2);
                    } else memset(buf, 0, n);
                    pcm_remember(&g_history[i], g->wt, buf, n);
                    if (!hide) ring_write(g, g->lw, buf, n);
                } else if (!ring_read(g, g->lw, buf, n)) pcm_remember(&g_history[i], g->wt, buf, n);
            }
            if (silence) {
                // Silence even the queued portion on first discovery, when enabling Controller only,
                // or when a decoder falls off the hook's list. Never zero bytes the mixer already consumed.
                uint32_t pr, read = r;
                if (!rd(g->hdr, &pr, sizeof pr) && pr < g->size && !(pr % frame)) {
                    uint32_t advance = (pr + g->size - r) % g->size;
                    played += advance < queued ? advance : queued;
                    read = advance < queued ? pr : w;
                }
                uint32_t late = played > g->wt ? (uint32_t)(played - g->wt) : 0;
                struct pcm_span span = pcm_mute_span(g->size, read, w, n, late, g->muted);
                if (span.len && ring_write(g, span.at, g_zero, span.len)) { g->hid_bad++; g->muted = 0; }
                else {
                    if (!g->muted && span.len && g_log)
                        g_log("passthru: stream %d muted from now (%.1f ms queued)", i, span.len / (frame * 48.0));
                    g->muted = span.len || g->muted;
                    if (n) {
                        g->hid_n++;
                        if (late) {
                            g->hid_late++;
                            if (g_log) g_log("passthru: late chunk, stream %d, %u B, play %u B into it, %.0f ms after it resolved, chunk %u of it",
                                             i, n, late, (now_ns() - g->t_res) / 1e6, g->hid_n);
                        } else {
                            uint32_t lead = (g->lw + g->size - read) % g->size;
                            if (!g->lead_min || lead < g->lead_min) g->lead_min = lead;
                        }
                    }
                }
            }
            play[i] = r;
            g->wt += n;
            g->lw = w;
        }
        uint64_t ts3 = now_ns();
        // Read what the game consumed, even if its ring has already wrapped. The played and
        // committed offsets came from the same header read so the copy cannot run past its history.
        for (int i = 0; i < NT; i++) {
            struct tgt *g = &T[i];
            if (!g->ring) continue;
            uint32_t r = play[i], n = (r + g->size - g->lr) % g->size;
            if (n) { uint64_t tn = now_ns(); if (!g->nr) g->rt0 = tn; g->rt1 = tn; g->nr++; if (!g->rmin || n < g->rmin) g->rmin = n; if (n > g->rmax) g->rmax = n; }
            if ((i == ti || g->mem) && atomic_load(&g_tee) && n) {
                static int16_t pcm[RING / 2];
                uint32_t got = pcm_recall(&g_history[i], g->rt, (uint8_t *)pcm, n);
                missing_pcm += (n - got) / (g->ch * 2);
                fifo_put(i, pcm, n / (g->ch * 2), g->ch);
            }
            g->rt += n;
            g->lr = r;
        }
        { uint64_t ts4 = now_ns(); static uint64_t mx[4], sm[4], nn; uint64_t dd[4] = { ts1 - ts0, ts2 - ts1, ts3 - ts2, ts4 - ts3 };
          for (int q = 0; q < 4; q++) { if (dd[q] > mx[q]) mx[q] = dd[q]; sm[q] += dd[q]; } nn++;
          static uint64_t lt; if (!lt) lt = ts4; if (ts4 - lt > 30000000000ull && g_log && nn) { lt = ts4;
            g_log("passthru: time per pass (avg / max ms): 10 Hz %.2f/%.1f, fast %.2f/%.1f, commits %.2f/%.1f, tee %.2f/%.1f, %lu passes",
                  sm[0] / 1e6 / nn, mx[0] / 1e6, sm[1] / 1e6 / nn, mx[1] / 1e6, sm[2] / 1e6 / nn, mx[2] / 1e6, sm[3] / 1e6 / nn, mx[3] / 1e6, (unsigned long)nn);
            memset(mx, 0, sizeof mx); memset(sm, 0, sizeof sm); nn = 0; } }
        watch_tick(t);
        if (atomic_load(&g_tee)) mix_out(ti); else for (int i = 0; i < NT; i++) T[i].fifo_frames = 0;
        usleep(1000);
    }
    return arg;
}

int pt_start(pid_t pid, void (*log)(const char *fmt, ...)) {
    g_pid = pid; g_log = log;
    pthread_t th;
    return pthread_create(&th, NULL, thread, NULL);
}
