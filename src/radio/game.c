// game.c - FruityFish's view of GTA VI: the process, the radio object, our station, its wheel label, the wheel
// buttons and the icon.
// Copyright (C) 2026 hadobedo. GPL-3.0-or-later (see LICENSE).
//
// Mostly plain reads and writes of game data through the SDK's kernel_proc_copyin / copyout. One code cave (the
// song-line blank, 32 bytes in the code segment's page padding) is the only code change; it is taken out again on
// "stop". Addresses are runtime VAs (image at 0x400000) of PPSA38500 v01.002.001. Every "(game fact: ...)" below
// was checked in the game code; NOTES.md lists the function and instructions for each.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <sys/types.h>
#include <sys/mman.h>
#include <sys/sysctl.h>
#include <sys/time.h>
#include <sys/user.h>
#include <ps5/kernel.h>
#include "game.h"
#include "../config.h"

#define GAME_TITLE   "PPSA38500"
#define GAME_COMM    "eboot.bin"

// radio object
#define RADIO_PTR    0xE0EC6C0ull   // (game fact: [RADIO_PTR] = radio object, e.g. 0xB12189)
#define R_UI_ROWS    0x8u           // (game fact: UI rows {u32 station hash, u32 text key, u64 icon key, u32}, 0x18 B)
#define R_UI_COUNT   0x10u          // (game fact: u16 number of UI rows, 0x6ECFE20)
#define R_LIST       0x40u          // (game fact: station pointer list, 256 slots up to +0x840, 0x6A9FC10)
#define R_COUNT      0x840u         // (game fact: u32 station count, 0x6A9FC09; 141 = all stations loaded)
#define R_WHEEL      0x964u         // (game fact: u32 stations on the wheel, sorted first in the list, 0x6A9FD4E)
#define R_LIST_DIRTY 0x978u         // (game fact: 1 = re-sort the list, cleared at 0x6A9FD55)
#define R_CALLBACKS  0xD88u         // (game fact: callback list {u32 cap, u32 count, u64 entries} = holder +0xD78 +0x10)
#define R_TUNED      0xF68u         // (game fact: tuned station, 0 = none; our heap dump, no code site found)
#define R_ON         0x1008u        // (game fact: u8 radio active, set every frame at 0x6C8BDE)
#define ST_ASSET     0x368u         // (game fact: station +0x368 = asset; asset +8 = u32 name hash, 0x1241D57)
#define AS_FLAGS     0x1u           // (game fact: asset flags; (f & 0xC) == 4 hides the station, 0x6A9FC39)
#define AS_HASH      0x8u
#define VAULT_HASH   0x914C61B6u    // The Vault (our station dump + RageForge catalog)

// wheel open
#define TIME_FLAGS   0xB1B71ACull   // (game fact: u16 time flags, rebuilt per frame in 0x152C790; bit 0x04 at 0x152D512)
#define CB_VTABLE    0xA6EE5A8ull   // (game fact: callback entry vtable, constructor 0x4CFC1E0)
#define SCRIPT_CTX   0xAFC28B8ull   // (game fact: 3 script context pointers, read at 0x14178CF)
#define DELEGATE_VT  0xA6AD150ull   // (game fact: delegate +8, set at 0x71EE4D6)
#define WHEEL_FN     0x0010A92Eu    // the radio wheel's station callback function (live probe, not a binary fact)
#define PAD_HELD     0xE463660ull   // (game fact: pad 0 = 0xE463630, held word +0x30 built at 0x881265D)
#define PAD_L2       0x1u           // (game fact: Sony L2 0x100 -> 0x1, R2 0x200 -> 0x2, L3 0x2 -> 0x200)
#define PAD_R2       0x2u
#define PAD_L3       0x200u

// text: a station name is a text object {vtable TEXT_VT, char *} found by its key in the text store
#define TEXT_VT      0xA7B7D20ull   // (game fact: vfunc +0x10 returns [obj+8]; vfunc +0 frees it, 0x8FCDBA0)
#define TX_SETS      0xEB6B2F8ull   // (game fact: text dictionary sets, lookup 0x236B340)
#define TX_ORDER     0xEB6B318ull   //   u64 search order (hi 32 = set index), count u32 at 0xEB6B314
#define TX_ORDER_N   0xEB6B314ull
#define TX_ID_BASE   0xEB6B208ull   //   handle = ((id - [BASE]) & 0x3FFFFF) | ([GEN] & 0x3F) << 22
#define TX_ID_GEN    0xEB6B20Cull
#define TX_POOL      0xEB6B238ull   // (game fact: store lookup 0x8FE9B30: pool, stride, count, loaded bitmap)
#define TX_STRIDE    0xEB6B240ull
#define TX_COUNT     0xEB6B244ull
#define TX_LOADED    0xEB6B258ull
// two label buffers, used in turn, in the page slack after the image's bss (memsz ends at 0xEBC54E8, mapped to
// 0xEBC8000; nothing in the game references it). Same place GTA6-FM-jellyfin used.
#define LBL_A        0xEBC6CC0ull
#define LBL_B        0xEBC6D80ull

// song line: "current track of a station" (rdi = station) returns NULL for ours
#define TRACK_FN     0x1F482B0ull   // (game fact: walks station +0x14 / +0x18 track objects; prologue below)
#define BLANK_CAVE   0x936B5A0ull   // page padding after the code segment (ends at 0x93692DC)
#define BLANK_VAR    0xEBC6E78ull   // u64: our station (bss slack)
static const uint8_t TRACK_PROLOGUE[7] = { 0x55, 0x48, 0x89, 0xE5, 0x41, 0x56, 0x53 };  // push rbp; mov rbp,rsp; push r14; push rbx

// queued script events (live label, wheel highlight)
#define EV_MGR       0xEB688E0ull   // (game fact: [EV_MGR] +0x30 u32 groups, +0x38 groups of 0x210 B, 0x33AE513)
#define EV_LISTEN    0x2C790E9Cu    // the radio wheel's listener (docs: game-radio.md)
#define EV_SELECT    0x984750E7u    // "station focused" event
#define EV_LIST      0x25F3C684u

// wheel icon
#define ICON_BUCKETS 0xE779C10ull   // (game fact: icon map lookup 0x101E2A0)
#define ICON_COUNTS  0xE777C00ull
#define ICON_PAGES   0xE776C00ull
#define ICON_SLOTS   0xEB6F230ull   // (game fact: [ICON_SLOTS] + (u16 [obj + 6] << 4), 0x4ADE5E)
#define TEX_VTABLE   0xA798C50ull   // (game fact: texture constructor 0x1081BD0)
#define TEX_BC7      0x62
#define ICON_BYTES   65536

static game_log_fn L;
// attach steps to leave out (radio.txt skip=, for finding a crash): b song-line blank, l label, i icon, m TV mute
char g_skip[8];
static pid_t g_pid = -1;
static uint64_t g_radio, g_station;

static int rd(uint64_t a, void *v, size_t n) { return g_pid > 0 && a ? kernel_proc_copyout(g_pid, (intptr_t)a, v, n) : -1; }
static int wr(uint64_t a, const void *v, size_t n) { return g_pid > 0 && a ? kernel_proc_copyin(g_pid, v, (intptr_t)a, n) : -1; }
static uint64_t r64(uint64_t a) { uint64_t v = 0; return rd(a, &v, 8) ? 0 : v; }
static uint32_t r32(uint64_t a) { uint32_t v = 0; return rd(a, &v, 4) ? 0 : v; }
static uint16_t r16(uint64_t a) { uint16_t v = 0; return rd(a, &v, 2) ? 0 : v; }
static double now_s(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (double)t.tv_sec + t.tv_nsec / 1e9; }

// code pages are execute-only: lift to +RW around the access, as the SDK's test_privileges sample does
// Code and read-only pages: written through the game's page tables (physical memory via the kernel's direct map), never
// by changing page protection: a protection change is per page, and other payloads' caves run from the same pages
// (a moment without X there kills the game). Same method as FruitBasket's host (prw).
static uint64_t g_dmap, g_cr3; static pid_t g_cr3_pid = -1;
static int cr3_of_game(void) {
    if (g_cr3_pid == g_pid && g_cr3) return 0;
    intptr_t proc = kernel_get_proc(g_pid); if (!proc || !KERNEL_OFFSET_VMSPACE_VM_PMAP) return -1;
    uint64_t vms = (uint64_t)kernel_getlong(proc + KERNEL_OFFSET_PROC_P_VMSPACE), d[2];
    if (!vms || kernel_copyout((intptr_t)(vms + KERNEL_OFFSET_VMSPACE_VM_PMAP + 32), d, sizeof d)) return -1;
    g_dmap = d[0] - d[1]; g_cr3 = d[1]; g_cr3_pid = g_pid;
    return 0;
}
static uint64_t v2p(uint64_t va, uint64_t *lim) {
    uint64_t e = g_cr3 & 0x000ffffffffff000ull;
    for (int sh = 39; sh >= 12; sh -= 9) {
        e = (uint64_t)kernel_getlong((intptr_t)(g_dmap + e + ((va >> sh) & 0x1ff) * 8));
        if (!(e & 1)) return (uint64_t)-1;
        if ((e & 0x80) || sh == 12) {
            e &= (1ull << 52) - (1ull << sh); e |= va & ((1ull << sh) - 1);
            if (lim) *lim = (e | ((1ull << sh) - 1)) + 1;
            return e;
        }
        e &= 0x000ffffffffff000ull;
    }
    return (uint64_t)-1;
}
static int code_rw(uint64_t a, void *v, size_t n, int write) {
    if (g_pid <= 0 || !a || cr3_of_game()) return -1;
    uint8_t *p = v;
    while (n) {
        uint64_t lim = 0, pa = v2p(a, &lim);
        if (pa == (uint64_t)-1 || lim <= pa) return -1;
        size_t c = (size_t)(lim - pa); if (c > n) c = n;
        if (write ? kernel_copyin(p, (intptr_t)(g_dmap + pa), c) : kernel_copyout((intptr_t)(g_dmap + pa), p, c)) return -1;
        a += c; p += c; n -= c;
    }
    return 0;
}

// ---- the process ----
int sceKernelGetAppInfo(pid_t pid, void *info);
static int is_title(pid_t pid) {   // the title id is found by its shape (4 capitals, 5 digits): its offset in the info isn't fixed
    uint8_t info[0x100]; memset(info, 0, sizeof info);
    if (sceKernelGetAppInfo(pid, info)) return 0;
    for (size_t i = 0; i + 9 <= sizeof info; i++) {
        size_t k;
        for (k = 0; k < 9; k++) { uint8_t c = info[i + k]; if (k < 4 ? (c < 'A' || c > 'Z') : (c < '0' || c > '9')) break; }
        if (k == 9) return !memcmp(info + i, GAME_TITLE, 9);
    }
    return 0;
}

static pid_t find_game(void) {
    int mib[4] = { CTL_KERN, KERN_PROC, KERN_PROC_PROC, 0 };
    size_t sz = 0;
    if (sysctl(mib, 4, NULL, &sz, NULL, 0)) return -1;
    sz += 16 * sizeof(struct kinfo_proc);
    uint8_t *buf = malloc(sz);
    if (!buf) return -1;
    pid_t found = -1;
    if (!sysctl(mib, 4, buf, &sz, NULL, 0)) {
        for (uint8_t *p = buf; p + sizeof(struct kinfo_proc) <= buf + sz; ) {
            struct kinfo_proc *k = (struct kinfo_proc *)p;
            if (k->ki_structsize <= 0) break;
            p += k->ki_structsize;
            if (k->ki_pid > 0 && !strncmp(k->ki_comm, GAME_COMM, sizeof GAME_COMM - 1) && is_title(k->ki_pid)) { found = k->ki_pid; break; }
        }
    }
    free(buf);
    return found;
}

int game_attach(game_log_fn log) {
    L = log;
    g_pid = find_game();
    g_radio = g_station = 0;
    if (g_pid < 0) return -1;
    L("game: %s pid %d", GAME_TITLE, (int)g_pid);
    return 0;
}
pid_t game_pid(void) { return g_pid; }
int game_alive(void) { return g_pid > 0 && find_game() == g_pid; }
double game_age(void) {   // seconds since the game process started (kinfo_proc ki_start), -1 if unknown
    if (g_pid <= 0) return -1;
    int mib[4] = { CTL_KERN, KERN_PROC, KERN_PROC_PID, (int)g_pid }; uint8_t b[8192]; size_t len = sizeof b;
    if (sysctl(mib, 4, b, &len, NULL, 0) || len < sizeof(struct kinfo_proc)) return -1;
    const struct kinfo_proc *k = (const struct kinfo_proc *)b; struct timeval now; gettimeofday(&now, NULL);
    return (double)(now.tv_sec - k->ki_start.tv_sec) + (now.tv_usec - k->ki_start.tv_usec) / 1e6;
}

int game_radio_ready(void) {
    uint64_t r = r64(RADIO_PTR);
    uint32_t n = r ? r32(r + R_COUNT) : 0;
    if (!r || n < 141 || n > 256) return 0;
    if (r != g_radio) L("game: radio object %llx, %u stations", (unsigned long long)r, n);
    g_radio = r;
    return 1;
}

// ---- our station: The Vault, unhidden ----
static uint64_t station_asset(uint64_t st) { return st ? r64(st + ST_ASSET) : 0; }
static void blank_song_line(uint64_t st);

uint64_t game_station_setup(void) {
    if (!game_radio_ready()) return 0;
    uint32_t n = r32(g_radio + R_COUNT);
    static uint64_t list[256];
    if (rd(g_radio + R_LIST, list, 8ull * n)) return 0;
    uint64_t st = 0, as = 0;
    for (uint32_t i = 0; i < n && !st; i++) {
        uint64_t a = station_asset(list[i]);
        if (a && r32(a + AS_HASH) == VAULT_HASH) { st = list[i]; as = a; }
    }
    if (!st) { L("game: The Vault (%08x) is not in the station list", VAULT_HASH); return 0; }
    uint8_t f = 0, one = 1;
    if (rd(as + AS_FLAGS, &f, 1)) return 0;
    if (f & 0x4) {
        uint8_t nf = (uint8_t)(f & ~0x4);
        if (wr(as + AS_FLAGS, &nf, 1) || wr(g_radio + R_LIST_DIRTY, &one, 1)) { L("game: could not unhide The Vault"); return 0; }
        L("game: The Vault on the wheel (flags %02x -> %02x)", f, nf);
    }
    if (st != g_station) L("game: our station = The Vault %llx", (unsigned long long)st);
    g_station = st;
    if (!strchr(g_skip, 'b')) blank_song_line(st);
    return st;
}

// ---- song line: blank for our station ----
// Cave: if (rdi == [BLANK_VAR] && rdi) return NULL; else <the site's own first 7 bytes>, jmp site + 7.
// If another payload already put a jmp on the site, the cave chains to that jmp's target instead.
static uint8_t g_site_orig[8];
static int g_blank_on;

static void blank_song_line(uint64_t st) {
    if (g_blank_on) return;
    uint8_t s[8], c[32];
    if (wr(BLANK_VAR, &st, 8)) { L("song line: var write failed"); return; }
    if (code_rw(TRACK_FN, s, 8, 0)) { L("song line: site unreadable"); return; }
    int32_t r1 = (int32_t)(BLANK_VAR - (BLANK_CAVE + 7)), r2;
    static const uint8_t head[20] = { 0x48, 0x8B, 0x05, 0, 0, 0, 0,    // mov rax, [rip + var]
                                      0x48, 0x85, 0xC0, 0x74, 0x08,    // test rax, rax; je cont
                                      0x48, 0x39, 0xC7, 0x75, 0x03,    // cmp rdi, rax; jne cont
                                      0x31, 0xC0, 0xC3 };              // xor eax, eax; ret
    memset(c, 0xCC, sizeof c);
    memcpy(c, head, sizeof head);
    memcpy(c + 3, &r1, 4);
    size_t cn;
    uint8_t site[8];
    memcpy(site, s, 8);
    if (s[0] == 0xE9) {                       // someone's jmp: chain to its target
        int32_t rel; memcpy(&rel, s + 1, 4);
        uint64_t old = TRACK_FN + 5 + (int64_t)rel;
        if (old == BLANK_CAVE) {              // an earlier run's: its cave tells what the site was
            uint8_t k[32];
            if (code_rw(BLANK_CAVE, k, 32, 0)) return;
            if (!memcmp(k + 20, TRACK_PROLOGUE, 7) && k[27] == 0xE9) { memcpy(g_site_orig, TRACK_PROLOGUE, 7); g_site_orig[7] = s[7]; }
            else if (k[20] == 0xE9) {
                int32_t cr; memcpy(&cr, k + 21, 4);
                int32_t orel = (int32_t)(BLANK_CAVE + 25 + (int64_t)cr - (TRACK_FN + 5));
                memcpy(g_site_orig, s, 8); memcpy(g_site_orig + 1, &orel, 4);
            } else return;
            g_blank_on = 1;
            L("song line: blank already in");
            return;
        }
        c[20] = 0xE9; r2 = (int32_t)(old - (BLANK_CAVE + 25)); memcpy(c + 21, &r2, 4); cn = 25;
        int32_t nrel = (int32_t)(BLANK_CAVE - (TRACK_FN + 5)); memcpy(site + 1, &nrel, 4);
    } else if (!memcmp(s, TRACK_PROLOGUE, 7)) {
        memcpy(c + 20, TRACK_PROLOGUE, 7);
        c[27] = 0xE9; r2 = (int32_t)(TRACK_FN + 7 - (BLANK_CAVE + 32)); memcpy(c + 28, &r2, 4); cn = 32;
        int32_t nrel = (int32_t)(BLANK_CAVE - (TRACK_FN + 5));
        site[0] = 0xE9; memcpy(site + 1, &nrel, 4); site[5] = 0x90; site[6] = 0x90;   // byte 7 stays
    } else { L("song line: unexpected site bytes %02x %02x %02x: not blanked", s[0], s[1], s[2]); return; }
    uint8_t cur[48];
    if (code_rw(BLANK_CAVE, cur, sizeof cur, 0)) { L("song line: cave area unreadable"); return; }
    if (memcmp(cur, c, cn)) {
        for (size_t i = 0; i < sizeof cur; i++) if (cur[i]) { L("song line: cave area not free"); return; }
        if (code_rw(BLANK_CAVE, c, cn, 1) || code_rw(BLANK_CAVE, cur, cn, 0) || memcmp(cur, c, cn)) { L("song line: cave write failed"); return; }
    }
    if (code_rw(TRACK_FN, site, 8, 1)) { L("song line: site write failed"); return; }   // one 8-byte write
    memcpy(g_site_orig, s, 8);
    g_blank_on = 1;
    L("song line: blank in (site %llx -> cave %llx, %s)", (unsigned long long)TRACK_FN, (unsigned long long)BLANK_CAVE,
      s[0] == 0xE9 ? "chained" : "own prologue");
}

static void unblank_song_line(void) {
    if (!g_blank_on) return;
    uint8_t s[8];
    if (!code_rw(TRACK_FN, s, 8, 0) && s[0] == 0xE9) {
        int32_t rel; memcpy(&rel, s + 1, 4);
        if (TRACK_FN + 5 + (int64_t)rel == BLANK_CAVE) {
            if (g_site_orig[0] == 0xE9) code_rw(TRACK_FN + 1, g_site_orig + 1, 4, 1);   // the other jmp's target again
            else code_rw(TRACK_FN, g_site_orig, 8, 1);
        }
    }
    uint64_t z = 0;
    wr(BLANK_VAR, &z, 8);                     // the cave stays (it passes everything through with var = 0)
    g_blank_on = 0;
    L("song line: blank out");
}

// ---- wheel label: The Vault's name text points at our buffer ----
// Text lookup as 0x236B340 does it: search order list (last first) -> dictionary set -> dictionaries (last first)
// -> store lookup (0x8FE9B30): open-addressed table of 0x110-byte groups, 16 control bytes (hash & 0x7F, 0x80 =
// empty) then 16 entries {u32 hash, u32, u64 text object}; group = (hash >> 7) & (capacity - 1).
static uint64_t text_in_dict(uint32_t handle, uint32_t hash) {
    uint32_t idx = handle & 0x3FFFFF;
    if (idx == 0x3FFFFF || idx >= r32(TX_COUNT)) return 0;
    uint64_t bits = r64(TX_LOADED), pool = r64(TX_POOL);
    uint8_t b = 0;
    if (!bits || !pool || rd(bits + (idx >> 3), &b, 1) || !(b & (1u << (idx & 7)))) return 0;
    uint64_t p = r64(pool + (uint64_t)idx * r32(TX_STRIDE));
    p = p ? r64(p) : 0;
    uint32_t cap = p ? r32(p) : 0;
    uint64_t groups = p ? r64(p + 8) : 0;
    if (!cap || !groups || (cap & (cap - 1)) || cap > 0x10000) return 0;
    for (uint32_t g = (hash >> 7) & (cap - 1), probes = 0; probes < cap; g = (g + 1) & (cap - 1), probes++) {
        uint8_t ctl[16];
        uint64_t gb = groups + (uint64_t)g * 0x110;
        if (rd(gb, ctl, 16)) return 0;
        int empty = 0;
        for (int s = 0; s < 16; s++) {
            if (ctl[s] == 0x80) empty = 1;
            if (ctl[s] == (hash & 0x7F) && r32(gb + 0x10 + s * 16) == hash) return r64(gb + 0x18 + s * 16);
        }
        if (empty) return 0;
    }
    return 0;
}
static uint64_t text_find(uint32_t hash) {
    uint32_t n = r32(TX_ORDER_N), base = r32(TX_ID_BASE), gen = (r32(TX_ID_GEN) & 0x3F) << 22;
    uint64_t order = r64(TX_ORDER), sets = r64(TX_SETS);
    if (!order || !sets || n > 256) return 0;
    for (uint32_t i = n; i-- > 0; ) {
        uint64_t set = r64(sets + (r64(order + i * 8ull) >> 32) * 8);
        uint32_t m = set ? r32(set + 4) : 0;
        uint64_t arr = set ? r64(set + 8) : 0;
        if (!arr || m > 4096) continue;
        for (uint32_t k = m; k-- > 0; ) {
            uint32_t id = r32(arr + k * 8ull + 4);
            if (!(~id & 0xFFFFFFF)) id = 0xFFFFFFF;
            uint64_t o = text_in_dict(((id - base) & 0x3FFFFF) | gen, hash);
            if (o) return o;
        }
    }
    return 0;
}

static uint64_t g_txt, g_txt_orig;           // The Vault's name text object and its own string pointer
static char g_label[0xC0];                   // what the label should say
static uint64_t vault_row(void) {             // The Vault's UI row
    uint64_t rows = g_radio ? r64(g_radio + R_UI_ROWS) : 0;
    uint16_t n = g_radio ? r16(g_radio + R_UI_COUNT) : 0;
    for (uint16_t i = 0; rows && i < n && i < 64; i++) if (r32(rows + i * 0x18ull) == VAULT_HASH) return rows + i * 0x18ull;
    return 0;
}
static int label_target(void) {             // 1 = g_txt is valid
    uint64_t vt = 0, str = 0;
    if (g_txt && !rd(g_txt, &vt, 8) && vt == TEXT_VT && !rd(g_txt + 8, &str, 8) &&
        (str == LBL_A || str == LBL_B || str == g_txt_orig)) return 1;
    if (g_txt) L("label: text object %llx changed: looking again", (unsigned long long)g_txt);
    g_txt = g_txt_orig = 0;
    uint64_t row = vault_row();
    uint32_t key = row ? r32(row + 4) : 0;
    uint64_t o = key ? text_find(key) : 0;
    if (!o || rd(o, &vt, 8) || vt != TEXT_VT || rd(o + 8, &str, 8) || !str) return 0;
    if (str == LBL_A || str == LBL_B) {      // still ours from a run that did not restore it: its saved original
        FILE *f = fopen(LABEL_STATE, "r");
        unsigned long long so = 0, sp = 0; int spid = 0;
        if (f) { if (fscanf(f, "%d %llx %llx", &spid, &so, &sp) != 3) spid = 0; fclose(f); }
        if (spid != (int)g_pid || so != o || !sp) {
            static int said;
            if (!said++) L("label: our buffer is in, original unknown: label not used");
            return 0;
        }
        str = sp;
    } else {
        FILE *f = fopen(LABEL_STATE, "w");
        if (f) { fprintf(f, "%d %llx %llx\n", (int)g_pid, (unsigned long long)o, (unsigned long long)str); fclose(f); }
    }
    char name[48] = { 0 };
    rd(str, name, sizeof name - 1);
    g_txt = o; g_txt_orig = str;
    L("label: The Vault's text %08x = object %llx \"%s\"", key, (unsigned long long)o, name);
    return 1;
}
static void live_request(void);
static void label_apply(void) {
    if (strchr(g_skip, 'l')) return;
    if (!g_station || !g_label[0] || !label_target()) return;
    uint64_t str = r64(g_txt + 8);
    if (str == LBL_A || str == LBL_B) {
        static char cur[sizeof g_label];
        if (!rd(str, cur, sizeof cur) && !strncmp(cur, g_label, sizeof cur)) return;
    }
    uint64_t buf = str == LBL_A ? LBL_B : LBL_A;
    size_t n = strlen(g_label) + 1;
    if (wr(buf, g_label, n) || wr(g_txt + 8, &buf, 8)) { L("label: write failed"); return; }
    L("label: \"%s\"", g_label);
    live_request();
}
void game_station_label(const char *text) {
    size_t n = strlen(text);
    if (n > sizeof g_label - 1) {             // cut on a UTF-8 boundary, never inside a ~token~
        n = sizeof g_label - 1;
        while (n && ((unsigned char)text[n] & 0xC0) == 0x80) n--;
        int tildes = 0;
        for (size_t i = 0; i < n; i++) tildes += text[i] == '~';
        if (tildes & 1) while (n && text[--n] != '~') {}
    }
    memcpy(g_label, text, n);
    g_label[n] = 0;
    label_apply();
}

int game_mute_hook(int on);
static void foot_unhook(void);
static void wheel_gate_out(void);
void game_station_restore(void) {
    game_mute_hook(0);
    wheel_gate_out();
    foot_unhook();
    unblank_song_line();
    uint64_t vt = 0, str = 0;
    if (g_txt && !rd(g_txt, &vt, 8) && vt == TEXT_VT && !rd(g_txt + 8, &str, 8) && (str == LBL_A || str == LBL_B)) {
        wr(g_txt + 8, &g_txt_orig, 8);
        L("label: The Vault's own name back");
    }
    g_label[0] = 0;
    g_txt = g_txt_orig = 0;
}

// ---- wheel open ----
// (game fact: a script function handle h is valid with bit 31 set; bits 28..30 = heap id (u32 at context +0x17E8,
//  0x36DB8A0), bits 0..3 = table, bits 4..19 = slot. Table t at context +0x15A0 + t * 0x40: +8 u64 base, +0x10 u32
//  capacity, +0x14 u32 stride; slot value masked to 56 bits = the delegate (0x137D8AC). Delegate +8 = DELEGATE_VT,
//  +0x10 = 0, +0x18 = function reference (0x71EE4CF).)
static uint32_t script_function(uint32_t h) {
    if (!(h & 0x80000000u)) return 0;
    uint64_t ctx[3];
    if (rd(SCRIPT_CTX, ctx, sizeof ctx)) return 0;
    uint32_t heap = (h >> 28) & 7, table = h & 0xF, slot = (h >> 4) & 0xFFFF;
    for (int i = 0; i < 3; i++) {
        if (!ctx[i] || r32(ctx[i] + 0x17E8) != heap) continue;
        struct { uint64_t base; uint32_t cap, stride; } t;
        if (rd(ctx[i] + 0x15A8 + table * 0x40ull, &t, sizeof t) || !t.base || t.stride != 8 || slot >= t.cap) return 0;
        uint64_t d = r64(t.base + slot * 8ull) & 0x00FFFFFFFFFFFFFFull, del[4];
        if (!d || rd(d, del, sizeof del) || del[1] != DELEGATE_VT || del[2]) return 0;
        return (uint32_t)del[3];
    }
    return 0;
}
// (game fact: callback entry = {u64 vtable CB_VTABLE, +8 i32 kind, +0xC u32 thread id, +0x10 u32 function handle,
//  +0x14 u32 id from a global counter}, 0x4CFC3D5..0x4CFC3FB)
static volatile int g_wheel_seen;        // radio_wheel_open's last answer (the main thread asks 20x a second)
static int radio_wheel_open_(void);
static int radio_wheel_open(void) { return g_wheel_seen = radio_wheel_open_(); }
static int radio_wheel_open_(void) {
    static uint32_t known_id;                // the wheel callback's id, once resolved (saves the handle walk)
    uint8_t tf[2];
    if (rd(TIME_FLAGS, tf, 2) || !(tf[0] & 0x04) || tf[1]) { known_id = 0; return 0; }
    struct { uint32_t cap, count; uint64_t arr; } cb;
    uint64_t ent[16];
    if (rd(g_radio + R_CALLBACKS, &cb, sizeof cb) || !cb.count || cb.count > 16 || cb.count > cb.cap || !cb.arr ||
        rd(cb.arr, ent, 8ull * cb.count)) return 0;
    for (uint32_t i = 0; i < cb.count; i++) {
        struct { uint64_t vt; int32_t kind; uint32_t thread, fn, id; } e;
        if (!ent[i] || rd(ent[i], &e, sizeof e) || e.vt != CB_VTABLE || e.kind != 1 || !e.id) continue;
        if (e.id == known_id) return 1;
        if (script_function(e.fn) == WHEEL_FN) { known_id = e.id; return 1; }
    }
    return 0;
}

// ---- the wheel's event queue (listener EV_LISTEN) ----
typedef struct { uint64_t key; uint32_t cap, count, head, tail; uint64_t ring; } ev_q;
typedef struct { uint32_t id, index; uint64_t list; uint32_t zero, arg; } ev_t;   // 24 bytes

static uint64_t ev_queue(ev_q *q) {           // address of the listener's queue entry, 0 = none
    uint64_t mgr = r64(EV_MGR), tab = mgr ? r64(mgr + 0x38) : 0;
    uint32_t n = mgr ? r32(mgr + 0x30) : 0;
    if (!tab || !n || n > 64) return 0;
    static uint8_t grp[0x210];
    for (uint32_t g = 0; g < n; g++) {
        if (rd(tab + g * 0x210ull, grp, sizeof grp)) return 0;
        for (int s = 0; s < 16; s++) {
            memcpy(q, grp + 0x10 + s * 0x20, sizeof *q);
            if (grp[s] < 0x80 && (uint32_t)q->key == EV_LISTEN)
                return q->cap && q->cap <= 64 && q->ring && q->head < q->cap && q->tail < q->cap && q->count <= q->cap
                       ? tab + g * 0x210ull + 0x10 + s * 0x20ull : 0;
        }
    }
    return 0;
}
static int ev_last_select(const ev_q *q, ev_t *out) {   // the newest "station focused" event still in the ring
    for (uint32_t k = 1; k <= q->cap; k++) {
        ev_t e;
        if (rd(q->ring + (uint64_t)((q->tail + q->cap - k) % q->cap) * sizeof e, &e, sizeof e)) return -1;
        if (e.id == EV_SELECT && (uint32_t)e.list == EV_LIST) { *out = e; return 0; }
    }
    return -1;
}
static int wheel_index(void) {                // our station's place on the wheel, -1 = not on it
    static uint64_t st[64];
    uint32_t w = r32(g_radio + R_WHEEL);
    if (w < 1 || w > 64 || rd(g_radio + R_LIST, st, w * 8ull)) return -1;
    for (uint32_t i = 0; i < w; i++) if (st[i] == g_station) return (int)i;
    return -1;
}

// the radio wheel is open and our station is tuned or highlighted
static int wheel_on_station(void) {
    if (!g_station || !g_radio || !radio_wheel_open()) return 0;
    if (r64(g_radio + R_TUNED) == g_station) return 1;
    ev_q q; ev_t e;
    int idx = wheel_index();
    return idx >= 0 && ev_queue(&q) && !ev_last_select(&q, &e) && e.index == (uint32_t)idx;
}

// ---- wheel buttons ----
// A trigger press = held two polls, or a tap (one poll, then released). After a skip: both triggers up for 150 ms,
// then 400 ms before the next. Only presses that began with the wheel on our station count.
int game_wheel_pad(void) {
    static uint32_t last, trig;
    static int trig_n, trig_done, trig_in;
    static double seen, lock, up;
    if (!g_station || !g_radio) return 0;
    uint32_t h = r32(PAD_HELD);
    double t = now_s();
    int open = wheel_on_station();
    if (open) seen = t;
    int r = 0;
    if (seen > 0 && t - seen <= 0.3 && (h & PAD_L3) && !(last & PAD_L3)) r = 2;
    uint32_t tr = h & (PAD_L2 | PAD_R2);
    int fire = 0;
    uint32_t which = 0;
    if (tr == PAD_L2 || tr == PAD_R2) {
        if (tr == trig) trig_n++; else { trig = tr; trig_n = 1; trig_in = open; }
        up = 0;
        if (trig_n == 2 && !trig_done) { fire = 1; which = tr; }
    } else {
        if (!tr && trig && trig_n == 1 && !trig_done) { fire = 1; which = trig; }
        if (!tr) { if (up == 0) up = t; if (t - up >= 0.15) trig_done = 0; } else up = 0;
        trig = 0; trig_n = 0;
    }
    if (fire && t >= lock && trig_in) { r = which == PAD_R2 ? 1 : -1; lock = t + 0.4; trig_done = 1; }
    last = h;
    return r;
}

// ---- live label ----
// The open wheel builds a station's label only on a "station focused" event. After a label change, one such event
// for the station the wheel already shows goes into the empty queue: the label is built again, no hop. Written
// slot first, then tail + 1, then count = 1, checked after each step; taken back out if not served in 2 s; off
// after two failures.
static struct { int req, pending, fails, off; double req_t, open_t, pad_t, q_t, sent_t; uint32_t pad, head, cap;
                uint64_t entry; } g_lv;
static void live_request(void) { g_lv.req = 1; g_lv.req_t = now_s(); }

static int ev_put(uint64_t e0, const ev_t *ev, uint32_t head, uint32_t cap) {   // 0 in, -1 nothing written, -2 raced
    ev_q q;
    uint64_t e = ev_queue(&q);
    if (!e || e != e0 || q.count || q.head != head || q.tail != head || q.cap != cap) return -1;
    uint64_t slot = q.ring + (uint64_t)head * sizeof *ev;
    uint32_t one = 1, nt = (head + 1) % cap;
    ev_t chk;
    if (wr(slot, ev, sizeof *ev)) return -1;
    if (ev_queue(&q) != e || q.count || q.head != head || q.tail != head) return -1;
    if (wr(e + 0x14, &nt, 4) || wr(e + 0xC, &one, 4)) return -2;
    if (ev_queue(&q) != e || rd(slot, &chk, sizeof chk) || memcmp(&chk, ev, sizeof chk)) return -2;
    return (q.count == 1 && q.head == head) || (!q.count && q.head == nt) ? 0 : -2;
}
static int ev_take_back(uint32_t head) {
    ev_q q;
    uint32_t zero = 0;
    if (ev_queue(&q) != g_lv.entry || q.count != 1 || q.head != head) return -1;
    wr(g_lv.entry + 0xC, &zero, 4);
    wr(g_lv.entry + 0x14, &head, 4);
    return ev_queue(&q) == g_lv.entry && !q.count && q.head == head && q.tail == head ? 0 : -1;
}
static void live_fail(const char *why) {
    L("live label: %s", why);
    g_lv.pending = 0;
    if (++g_lv.fails >= 2 && !g_lv.off) { g_lv.off = 1; L("live label: off until the game restarts"); }
}

void game_tune_tick(void);
void game_live_tick(void) {
    static double label_t;
    if (!g_station || !g_radio) return;
    game_tune_tick();
    double t = now_s();
    if (t - label_t >= 1.0) { label_t = t; label_apply(); }   // keeps the label if the game reloads its text
    if (g_lv.off) { g_lv.req = 0; return; }
    int open = wheel_on_station();
    if (!open) g_lv.open_t = t;
    uint32_t h = r32(PAD_HELD);
    if (h != g_lv.pad || (h & (PAD_L2 | PAD_R2))) { g_lv.pad = h; g_lv.pad_t = t; }
    int idle = t - g_lv.pad_t >= 0.15;
    ev_q q;
    uint64_t e = ev_queue(&q);
    if (!e || q.count || q.head != g_lv.head || q.cap != g_lv.cap) { g_lv.q_t = t; if (e) { g_lv.head = q.head; g_lv.cap = q.cap; } }
    if (!g_lv.pending) {
        if (!g_lv.req) return;
        if (t - g_lv.req_t > 5 || (!open && t - g_lv.req_t > 0.6)) { g_lv.req = 0; return; }   // the next view builds it
        if (!open || t - g_lv.open_t < 0.15 || !idle || !e || q.head != q.tail || t - g_lv.q_t < 0.15 || t - g_lv.sent_t < 0.6) return;
        int idx = wheel_index();
        ev_t last;
        g_lv.req = 0;
        if (idx < 0 || ev_last_select(&q, &last) || last.index != (uint32_t)idx) return;   // highlight elsewhere
        ev_t ev = { EV_SELECT, (uint32_t)idx, last.list, 0, 7 };
        g_lv.entry = e; g_lv.head = q.head; g_lv.sent_t = t;
        int r = ev_put(e, &ev, q.head, q.cap);
        if (r == -1) return;
        if (r == -2) { L("live label: the wheel pushed at the same time: its event stands"); return; }
        g_lv.pending = 1;
        return;
    }
    if (!e || e != g_lv.entry) { live_fail("queue moved"); return; }
    uint32_t next = (g_lv.head + 1) % q.cap;
    if (!q.count && q.head == next) { g_lv.pending = 0; g_lv.fails = 0; L("live label: rebuilt in %.0f ms", (t - g_lv.sent_t) * 1000); return; }
    if (!(q.count == 1 && q.head == g_lv.head)) { g_lv.pending = 0; L("live label: the wheel moved: its choice stands"); return; }
    if (t - g_lv.sent_t > 2) live_fail(ev_take_back(g_lv.head) ? "not served in 2 s" : "not served in 2 s: taken back out");
}

// ---- wheel icon ----
// (game fact, 0x101E2A0: bucket [ICON_BUCKETS + (key & 0xFFF) * 8], u16 count [ICON_COUNTS + (key & 0xFFF) * 2],
// sorted u64 entries whose low 41 bits == key >> 23; object = [[ICON_PAGES + bits 41..48 * 8]] + bits 49..63 * 8;
// texture = [[ICON_SLOTS] + (u16 [object + 6] << 4)]; texture u16 width / height at +0x38 / +0x3A, u8 format at
// +0x3F, pixel memory at +0x18.) The UI row's icon key is row +8.
static uint64_t icon_texture(uint64_t key) {   // a 256x256 BC7 icon texture by its key, else 0
    if (!key) return 0;
    uint32_t b = (uint32_t)(key & 0xFFF);
    uint64_t bucket = r64(ICON_BUCKETS + b * 8ull), ent = 0;
    uint16_t cnt = r16(ICON_COUNTS + b * 2ull);
    for (uint16_t i = 0; bucket && i < cnt && i < 512 && !ent; i++) {
        uint64_t e = r64(bucket + i * 8ull);
        if ((e & ((1ull << 41) - 1)) == key >> 23) ent = e;
    }
    if (!ent) return 0;
    uint64_t page = r64(ICON_PAGES + ((ent >> 41) & 0xFF) * 8), obj = page ? r64(page) + (ent >> 49) * 8 : 0;
    uint64_t slots = r64(ICON_SLOTS);
    if (!obj || !slots) return 0;
    uint64_t tex = r64(slots + ((uint64_t)r16(obj + 6) << 4));
    uint16_t wh[2] = { 0, 0 }; uint8_t fmt = 0;
    if (!tex || r64(tex) != TEX_VTABLE || rd(tex + 0x38, wh, 4) || rd(tex + 0x3F, &fmt, 1) ||
        wh[0] != 256 || wh[1] != 256 || fmt != TEX_BC7) return 0;
    return tex;
}
static uint64_t vault_texture(void) { uint64_t row = vault_row(); return row ? icon_texture(r64(row + 8)) : 0; }
static uint64_t station_texture(uint64_t st) {     // a station's wheel icon (its UI row by the asset's name hash)
    uint32_t h = r32(station_asset(st) + AS_HASH);
    uint64_t rows = g_radio ? r64(g_radio + R_UI_ROWS) : 0;
    uint16_t c = g_radio ? r16(g_radio + R_UI_COUNT) : 0;
    for (uint16_t i = 0; h && rows && i < c && i < 256; i++)
        if (r32(rows + i * 0x18ull) == h) return icon_texture(r64(rows + i * 0x18ull + 8));
    return 0;
}

static uint8_t g_orig[ICON_BYTES], g_ours[ICON_BYTES], g_stn[ICON_BYTES];
static int g_have_orig, g_ours_on;
static uint64_t g_icon_st, g_stn_of;         // pocket radio: show this station's icon (copied in g_stn) in our texture
static int g_stn_in;                         // g_stn is in the texture now
static uint64_t g_pix;                       // the texture's pixel memory as last seen

static void save_original(const uint8_t *cur) {
    FILE *f = fopen(ICON_BACKUP, "rb");      // a backup from an earlier run is the real one (this may be our cover)
    if (f) { g_have_orig = fread(g_orig, 1, ICON_BYTES, f) == ICON_BYTES; fclose(f); }
    if (g_have_orig) return;
    memcpy(g_orig, cur, ICON_BYTES); g_have_orig = 1;
    if ((f = fopen(ICON_BACKUP, "wb"))) { fwrite(g_orig, 1, ICON_BYTES, f); fclose(f); }
}

void game_icon_tick(void) {
    if (strchr(g_skip, 'i')) return;
    uint64_t tex = vault_texture(), pix = tex ? r64(tex + 0x18) : 0;
    if (!pix) return;
    if (pix != g_pix) {                      // first sight, or the game reloaded the texture
        static uint8_t cur[ICON_BYTES];
        if (rd(pix, cur, ICON_BYTES)) return;
        if (!g_have_orig) save_original(cur);
        g_pix = pix;
        L("icon: The Vault texture %llx, pixels %llx", (unsigned long long)tex, (unsigned long long)pix);
        if (g_ours_on) wr(pix, g_ours, ICON_BYTES);
        return;
    }
    // pocket radio: the car plays a game station: its icon in our texture (the phone's art), except while the radio
    // wheel is open (there our slot shows our cover / icon, the game's own slot its icon)
    int stn = g_icon_st && !g_wheel_seen;
    if (stn && g_stn_of != g_icon_st) {
        uint64_t t2 = station_texture(g_icon_st), p2 = t2 ? r64(t2 + 0x18) : 0;
        if (!p2 || rd(p2, g_stn, ICON_BYTES)) stn = 0; else g_stn_of = g_icon_st;
    }
    if (stn) {
        uint8_t a[16];
        if (!g_stn_in || (!rd(pix, a, 16) && memcmp(a, g_stn, 16))) {
            if (!g_stn_in) L("icon: station %llx's icon in (pixels %llx)", (unsigned long long)g_icon_st, (unsigned long long)pix);
            wr(pix, g_stn, ICON_BYTES); g_stn_in = 1;
        }
        return;
    }
    if (g_stn_in) {                          // back from a station's icon: ours, or the game's own
        g_stn_in = 0;
        L("icon: ours back (pixels %llx)", (unsigned long long)pix);
        if (g_ours_on) wr(pix, g_ours, ICON_BYTES); else if (g_have_orig) wr(pix, g_orig, ICON_BYTES);
        return;
    }
    if (!g_ours_on) return;
    uint8_t a[16], b[16];                    // two sample blocks still ours? else the game rewrote the pixels
    if (rd(pix, a, 16) || rd(pix + ICON_BYTES / 2 + 512, b, 16)) return;
    if (memcmp(a, g_ours, 16) || memcmp(b, g_ours + ICON_BYTES / 2 + 512, 16)) wr(pix, g_ours, ICON_BYTES);
}
void game_icon_station(uint64_t st) { g_icon_st = st; }   // 0: our cover / icon again (game_icon_tick applies it)

void game_icon_set(const uint8_t *bc7) {
    g_ours_on = bc7 != NULL;
    if (bc7) memcpy(g_ours, bc7, ICON_BYTES);
    uint64_t tex = vault_texture(), pix = tex ? r64(tex + 0x18) : 0;
    if (g_stn_in) return;                    // a station's icon is in: ours goes in when it leaves
    if (pix && pix == g_pix) {
        if (bc7) wr(pix, g_ours, ICON_BYTES);
        else if (g_have_orig) wr(pix, g_orig, ICON_BYTES);
    } else game_icon_tick();
}

// ---- a station's name and its current song (the phone's "pocket radio") ----
// Song text as the game's natives build it (0x6ED3E37 / 0x6ED6877): the station's current track object (TRACK_FN's
// walk: station +0x14 count, +0x18 array, last first; type +0x90 & 0x1F == 1, state +0x54), its text markers
// {u32 ms, u32 id} (count +0xBC, array +0xC0): the last one at or before the play time; texts "<id>S" (title) and
// "<id>A" (artist), keyed by the game's lowercase one-at-a-time hash.
static uint32_t atstr_hash(const char *s) {
    uint32_t h = 0;
    for (; *s; s++) { unsigned char c = (unsigned char)*s; if (c >= 'A' && c <= 'Z') c += 32; if (c == '\\') c = '/';
                      h += c; h += h << 10; h ^= h >> 6; }
    h += h << 3; h ^= h >> 11; h += h << 15;
    return h;
}
static int text_str(uint32_t key, char *out, size_t n) {
    out[0] = 0;
    uint64_t o = key ? text_find(key) : 0, vt = 0, str = 0;
    if (!o || rd(o, &vt, 8) || vt != TEXT_VT || rd(o + 8, &str, 8) || !str) return -1;
    if (rd(str, out, n - 1)) { out[0] = 0; return -1; }
    out[n - 1] = 0;
    return 0;
}
uint64_t game_tuned(void) { return g_radio ? r64(g_radio + R_TUNED) : 0; }
static uint64_t station_track(uint64_t st) {
    uint32_t n = r32(st + 0x14);
    uint64_t arr = r64(st + 0x18);
    if (!arr || n > 64) return 0;
    for (uint32_t i = n; i-- > 0; ) {
        uint64_t t = r64(arr + i * 8ull);
        if (!t || (r32(t + 0x90) & 0x1F) != 1) continue;
        uint32_t s = r32(t + 0x54);
        uint8_t live = 0; rd(t + 0x62, &live, 1);
        if (s == 5 || (s >= 2 && s <= 4 && live)) return t;
    }
    return 0;
}
int game_station_name(uint64_t st, char *name, size_t n) {
    name[0] = 0;
    uint32_t h = r32(station_asset(st) + AS_HASH);
    uint64_t rows = g_radio ? r64(g_radio + R_UI_ROWS) : 0;
    uint16_t c = g_radio ? r16(g_radio + R_UI_COUNT) : 0;
    for (uint16_t i = 0; h && rows && i < c && i < 256; i++)
        if (r32(rows + i * 0x18ull) == h) return text_str(r32(rows + i * 0x18ull + 4), name, n);
    return -1;
}
void game_track_diag(void) {
    uint64_t st = game_tuned();
    char nm[64];
    game_station_name(st, nm, sizeof nm);
    L("trackinfo: tuned %llx \"%s\", %u tracks", (unsigned long long)st, nm, st ? r32(st + 0x14) : 0);
    uint64_t arr = st ? r64(st + 0x18) : 0;
    for (uint32_t i = 0; arr && i < r32(st + 0x14) && i < 16; i++) {
        uint64_t t = r64(arr + i * 8ull);
        if (!t) continue;
        double d[4]; rd(t + 0x70, d, sizeof d);
        uint8_t live = 0; rd(t + 0x62, &live, 1);
        uint64_t vt = r64(t), as = r64(t + 0x2F8);
        L("  %u: %llx vt %llx (+0x90 %llx) type %x state %u live %u asset %llx hash %08x  70 %.3f 78 %llx 80 %.3f 88 %.3f markers %u",
          i, (unsigned long long)t, (unsigned long long)vt, (unsigned long long)r64(vt + 0x90), r32(t + 0x90) & 0x1F, r32(t + 0x54),
          live, (unsigned long long)as, r32(as + 8), d[0], (unsigned long long)r64(t + 0x78), d[2], d[3], r32(t + 0xBC));
        uint64_t m = r64(t + 0xC0);
        for (uint32_t k = 0; m && k < r32(t + 0xBC) && k < 6; k++) {
            uint32_t e[2]; rd(m + k * 8ull, e, 8);
            char key[16], ti[96], ar[96];
            snprintf(key, sizeof key, "%uS", e[1]); text_str(atstr_hash(key), ti, sizeof ti);
            snprintf(key, sizeof key, "%uA", e[1]); text_str(atstr_hash(key), ar, sizeof ar);
            L("     marker %u: %u ms id %u \"%s\" / \"%s\"", k, e[0], e[1], ti, ar);
        }
    }
    uint64_t cur = st ? station_track(st) : 0;
    L("trackinfo: current track %llx", (unsigned long long)cur);
}

// The tuned game station now (not ours; radio on): its name, song title / artist (cached: a text lookup reads ~60 KB
// of the game's memory), elapsed and length of the song in ms. 0 ok, -1 none.
// Play time as the track's vfunc +0x90 (0x135FB60): max(0, clock - start + offset) s, start +0x80 (< 0: not
// started), offset +0x88, clock = [CLOCKS] + i * 0x468 + 0x45A8 for i = u16 [[track +0x78] +8] (valid while +0x4A08 == 1).
#define CLOCKS 0xEBBB860ull
static double track_secs(uint64_t t) {
    double st = 0, off = 0, clk = 0;
    rd(t + 0x80, &st, 8); rd(t + 0x88, &off, 8);
    if (st < 0) return off;
    uint16_t i = r16(r64(t + 0x78) + 8);
    uint64_t c = r64(CLOCKS);
    uint8_t ok = 0;
    if (!c || i > 0xCC || rd(c + i * 0x468ull + 0x4A08, &ok, 1) || ok != 1 || rd(c + i * 0x468ull + 0x45A8, &clk, 8)) return off;
    double s = clk - st + off;
    return s > 0 ? s : 0;
}
int game_station_now(char *station, size_t sn, char *title, size_t tn, char *artist, size_t an, int *el_ms, int *len_ms) {
    static uint64_t c_st; static char c_name[64];
    static uint32_t c_id; static char c_ti[128], c_ar[128];
    uint8_t on = 0;
    uint64_t st = game_tuned();
    if (!g_radio || rd(g_radio + R_ON, &on, 1) || !on || !st || st == g_station) return -1;
    uint64_t t = station_track(st);
    if (!t) return -1;
    if (st != c_st) { c_st = st; game_station_name(st, c_name, sizeof c_name); c_id = 0; }
    uint32_t n = r32(t + 0xBC), ms = (uint32_t)(track_secs(t) * 1000.0), id = 1, from = 0, to = 0;
    uint64_t m = r64(t + 0xC0);
    if (n > 512) n = 0;
    for (uint32_t k = 0; m && k < n; k++) {         // the last marker at or before the play time (as 0x6ED3F74)
        uint32_t e[2];
        if (rd(m + k * 8ull, e, 8)) break;
        if (e[0] > ms) { to = e[0]; break; }
        id = e[1]; from = e[0];
    }
    if (id != c_id) {
        char key[16];
        c_id = id;
        snprintf(key, sizeof key, "%uS", id); text_str(atstr_hash(key), c_ti, sizeof c_ti);
        snprintf(key, sizeof key, "%uA", id); text_str(atstr_hash(key), c_ar, sizeof c_ar);
    }
    snprintf(station, sn, "%s", c_name);
    snprintf(title, tn, "%s", c_ti);
    snprintf(artist, an, "%s", c_ar);
    *el_ms = (int)(ms - from);
    *len_ms = to > from ? (int)(to - from) : -1;
    return 0;
}

// ---- TV mute: the stream decoder's Read wrapped ----
// The mixer takes a stream's audio through the decoder's Read (vtable 0xA7959A0 +0x50 = 0x8790A20: copies samples
// from the ring at the play position, returns the count; Advance at +0x58 then moves the play position). The vtable
// slot goes to a cave that calls Read, then zeros what it copied when the decoder is in MUTE_LIST (16 pointers): the
// TV gets silence, the ring keeps the audio (the controller's copy reads it). One 8-byte write puts it in or out.
#define DEC_VT_READ  0xA7959F0ull   // (game fact: decoder vtable 0xA7959A0 +0x50, the only reference to Read)
#define DEC_READ     0x8790A20ull
#define MUTE_CAVE    0x936B800ull   // page padding after the code segment (BLANK_CAVE's page)
#define MUTE_LIST    (MUTE_CAVE - 0x80)   // 16 x u64 just before the code, in the same padding (the bss slack is other
                                         // payloads' room: 0xEBC5500.., 0xEBC7000.. hold their data; someone's code starts at
                                         // 0x936B880, right after ours); written with code_rw
static const uint8_t MUTE_CODE[67] = {
    0x53, 0x41, 0x54, 0x41, 0x55, 0x48, 0x89, 0xFB, 0x49, 0x89, 0xF4,   // push rbx, r12, r13; rbx = this; r12 = out
    0xE8, 0, 0, 0, 0,                                                   // call Read
    0x48, 0x8D, 0x0D, 0, 0, 0, 0,                                       // lea rcx, [MUTE_LIST]
    0x41, 0xB8, 0x10, 0x00, 0x00, 0x00,                                 // mov r8d, 16
    0x48, 0x39, 0x19, 0x74, 0x0B, 0x48, 0x83, 0xC1, 0x08, 0x41, 0xFF, 0xC8, 0x75, 0xF2, 0xEB, 0x10,   // this in the list?
    0x41, 0x89, 0xC5, 0x4C, 0x89, 0xE7, 0x8D, 0x0C, 0x00, 0x31, 0xC0, 0xF3, 0xAA, 0x44, 0x89, 0xE8,   // zero 2 x count bytes
    0x41, 0x5D, 0x41, 0x5C, 0x5B, 0xC3 };                               // pop r13, r12, rbx; ret
static int g_mute_on;
int game_mute_hook(int on) {        // 0 ok (in / out), -1 not done
    if (on && strchr(g_skip, 'm')) return -1;
    uint64_t cur = 0;
    if (code_rw(DEC_VT_READ, &cur, 8, 0)) { L("tv mute: vtable unreadable"); return -1; }
    if (!on) {
        uint64_t z[16] = {0};
        if (g_mute_on) code_rw(MUTE_LIST, z, sizeof z, 1);
        if (cur == MUTE_CAVE) { uint64_t o = DEC_READ; if (code_rw(DEC_VT_READ, &o, 8, 1)) { L("tv mute: restore failed"); return -1; } }
        if (g_mute_on) L("tv mute: hook out");
        g_mute_on = 0;
        return 0;
    }
    if (cur != DEC_READ && cur != MUTE_CAVE) { L("tv mute: Read slot holds %llx (someone else's): not hooked", (unsigned long long)cur); return -1; }
    uint8_t c[sizeof MUTE_CODE], have[sizeof MUTE_CODE];
    memcpy(c, MUTE_CODE, sizeof c);
    int32_t r1 = (int32_t)(DEC_READ - (MUTE_CAVE + 16)), r2 = (int32_t)(MUTE_LIST - (MUTE_CAVE + 23));
    memcpy(c + 12, &r1, 4); memcpy(c + 19, &r2, 4);
    if (code_rw(MUTE_CAVE, have, sizeof have, 0)) { L("tv mute: cave area unreadable"); return -1; }
    if (memcmp(have, c, sizeof c)) {                // not this code: free, or ours with another list address (an older build)
        int ours = !memcmp(have, c, 19) && !memcmp(have + 23, c + 23, sizeof c - 23), zero = 1;
        for (size_t i = 0; i < sizeof have; i++) if (have[i]) zero = 0;
        if (!ours && !zero) { L("tv mute: cave area not free"); return -1; }
        uint64_t lst[16];
        if (code_rw(MUTE_LIST, lst, sizeof lst, 0)) { L("tv mute: list area unreadable"); return -1; }
        for (int i = 0; i < 16; i++) if (lst[i]) { L("tv mute: list area not free"); return -1; }
        if (code_rw(MUTE_CAVE, c, sizeof c, 1) || code_rw(MUTE_CAVE, have, sizeof have, 0) || memcmp(have, c, sizeof c)) { L("tv mute: cave write failed"); return -1; }
    }
    if (cur != MUTE_CAVE) { uint64_t n = MUTE_CAVE; if (code_rw(DEC_VT_READ, &n, 8, 1)) { L("tv mute: vtable write failed"); return -1; } }
    g_mute_on = 1;
    L("tv mute: hook in (decoder Read -> cave %llx, list %llx)", (unsigned long long)MUTE_CAVE, (unsigned long long)MUTE_LIST);
    return 0;
}
uint64_t game_mute_list_addr(void) { return g_mute_on ? MUTE_LIST : 0; }
int game_mute_write(const uint64_t *list) { return g_mute_on ? code_rw(MUTE_LIST, (void *)list, 16 * 8, 1) : -1; }
void game_peek(uint64_t a, int n) {   // diagnostics: n x 32 bytes at a
    for (int i = 0; i < n; i++) {
        uint64_t q[4] = {0}; rd(a + i * 32ull, q, sizeof q);
        L("peek %llx: %016llx %016llx %016llx %016llx", (unsigned long long)(a + i * 32ull), (unsigned long long)q[0],
          (unsigned long long)q[1], (unsigned long long)q[2], (unsigned long long)q[3]);
    }
}

// ---- tune: pick the station the player hears (docs: scratch RE, emitter request lists) ----
// Each radio emitter (one per vehicle radio, one for the player on foot) keeps a request list sorted by priority; the
// game copies list[0] into +0x1D0 every frame (0x48DF270) and retunes when it differs from +0x1C0 (0x1243BC5). R_TUNED
// is recomputed from the emitter every frame (0x6C8E12), so writing it is useless.
#define PLAYER_PED_PTR 0xE0DBCB0ull   // (game fact: [..]+0x20 -> +0x60 = u64 key of the player's ped emitter, 0x6C83F6)
#define R_PEDMAP_N     0xFA8u         // (game fact: u32 groups (pow2), groups of 0x110 at +0xFB0, 0x6C8417)
#define R_PEDMAP       0xFB0u
#define R_VEH          0xF98u         // (game fact: player's vehicle entity, 0x6C8491)
#define R_IN_VEH       0x1007u        // (game fact: u8 bit 0 = player in R_VEH, 0x6C8CD1)
#define ENT_IDX_MUL    0xE0DBC74ull   // (game fact: entity id -> info, 0x68BD60)
#define ENT_IDX_TAB    0xE0DBC80ull
#define ENT_POOL       0xE0DBC90ull
#define HOLDER_FN      0x19B1F90ull   // (game fact: vfunc +0x170 fast path = obj+0x1B0, 0x6C80D8)
#define COMP_POOL      0xB194E20ull   // (game fact: component handle pool, 0x6C85AB)
#define RADIO_COMP     0x6E24E5B7u
#define EM_PED_VT      0xA750D40ull   // (game fact: 0x6AA0CFD)
#define EM_VEH_VT      0xA750FA0ull   // (game fact: 0x4DBB79B, component +0x70)
#define EM_ON          0x3D7u
#define EM_PLAYING     0x1C0u
#define EM_WANTED      0x1D0u
#define EM_ST_LIST     0x290u         // {u32 cap, u32 count, u64 data}; entries 0x18 {u64 st, u32 t, u32 owner, i32 prio, u8, u8}
#define EM_ON_LIST     0x2B0u         // entries 0x14 {u32 1 = on / 2 = off, u32 t, u32 owner, i32 prio, u8, u8}
#define GAME_TIME      0xEB99610ull   // (game fact: u32 stamped into requests, 0x364969B)

static uint64_t ped_emitter(void) {
    uint64_t p = r64(PLAYER_PED_PTR), q = p ? r64(p + 0x20) : 0, key = q ? r64(q + 0x60) : 0;
    uint32_t n = r32(g_radio + R_PEDMAP_N); uint64_t grp = r64(g_radio + R_PEDMAP);
    if (!key || !n || (n & (n - 1)) || n > 64 || !grp) return 0;
    uint8_t g[0x110];
    for (uint32_t i = 0, gi = ((uint32_t)key >> 7) & (n - 1); i < n; i++, gi = (gi + 1) & (n - 1)) {
        if (rd(grp + gi * 0x110ull, g, sizeof g)) return 0;
        int empty = 0;
        for (int s = 0; s < 16; s++) {
            if (g[s] & 0x80) { empty = 1; continue; }
            uint64_t k, v; memcpy(&k, g + 0x10 + s * 16, 8); memcpy(&v, g + 0x18 + s * 16, 8);
            if (g[s] == ((uint32_t)key & 0x7F) && k == key) return v && r64(v) == EM_PED_VT ? v : 0;
        }
        if (empty) return 0;
    }
    return 0;
}
static uint64_t veh_emitter(int log) {
#define VF(...) do { if (log) L("tune: vehicle: " __VA_ARGS__); return 0; } while (0)
    uint64_t veh = r64(g_radio + R_VEH); if (!veh) VF("none");
    uint32_t id = r32(veh + 0x9C); if ((id & 0x3E0000) != 0x40000) VF("id %x", id);
    uint32_t mul = r32(ENT_IDX_MUL), i = (id & 0x1FFFF) * mul + 9;
    uint64_t tab = r64(ENT_IDX_TAB);
    uint16_t s = r16(tab + 2ull * i); if (s == 0xFFFF) VF("id %x mul %u tab %llx slot ffff", id, mul, (unsigned long long)tab);
    uint64_t ep = r64(ENT_POOL), info = s * r64(ep + 0x98) + r64(ep + 0x90);
    uint64_t obj = r64(info + 0x28), fn = obj ? r64(r64(obj) + 0x170) : 0;
    if (!obj || fn != HOLDER_FN) VF("id %x slot %u info %llx obj %llx holder vfunc %llx", id, s, (unsigned long long)info, (unsigned long long)obj, (unsigned long long)fn);
    uint64_t h = obj + 0x1B0; uint8_t f = 0; rd(h + 0x3E, &f, 1); if (!(f & 8)) VF("holder %llx flags %x", (unsigned long long)h, f);
    uint16_t n = r16(h + 0x18); uint64_t arr = r64(h + 0x10); if (!n || n > 256 || !arr) VF("components %u at %llx", n, (unsigned long long)arr);
    for (uint16_t k = 0; k < n; k++) {
        struct { uint32_t type; uint16_t idx, pad; } e;
        if (rd(arr + 8ull * k, &e, 8) || e.type != RADIO_COMP) continue;
        uint64_t P = r64(COMP_POOL), base = P ? r64(P) : 0;
        uint32_t gen = base ? r32(r64(P + 0x20) + 4ull * e.idx) : 0, mask = r32(P + 0x28);
        if (!base || (~gen & mask)) VF("pool %llx idx %u gen %x mask %x", (unsigned long long)base, e.idx, gen, mask);
        uint64_t slot = base + (uint64_t)e.idx * r32(P + 8), c = r64(slot);   // pointer or inline: whichever holds the emitter
        if (r64(slot + 0x70) == EM_VEH_VT) return slot + 0x70;
        if (c && r64(c + 0x70) == EM_VEH_VT) return c + 0x70;
        VF("pool %llx idx %u stride %u slot %llx [slot] %llx [slot+70] %llx", (unsigned long long)base, e.idx, r32(P + 8),
           (unsigned long long)slot, (unsigned long long)c, (unsigned long long)r64(slot + 0x70));
    }
    if (log) { L("tune: vehicle: no radio component among %u:", n); for (uint16_t k = 0; k < n && k < 24; k++) { uint32_t e[2]; rd(arr + 8ull * k, e, 8); L("tune:   %08x %x", e[0], e[1]); } }
    return 0;
#undef VF
}
static uint64_t player_emitter(int foot, int log) {   // foot = 1: the on-foot emitter even while it is off
    uint64_t E = ped_emitter(); uint8_t on = 0, inv = 0;
    if (E) rd(E + EM_ON, &on, 1);
    rd(g_radio + R_IN_VEH, &inv, 1);
    if (E && (on || (foot && !(inv & 1)))) return E;
    return (inv & 1) ? veh_emitter(log) : 0;
}
// write the top request of list l: 0 ok, 1 appended into spare room, < 0 failed
static int req_top(uint64_t E, uint32_t l, const void *val, size_t vlen, uint32_t stride, int32_t prio) {
    struct { uint32_t cap, count; uint64_t data; } h;
    if (rd(E + l, &h, sizeof h) || !h.data || h.count > 64 || h.cap > 64) return -1;
    if (h.count) {
        if (wr(h.data, val, vlen)) return -2;
        return r64(E + l + 8) == h.data ? 0 : -3;
    }
    if (!h.cap) return -4;
    uint8_t ent[0x18] = {0}; uint32_t t = r32(GAME_TIME), own = 0xFFFFFFFFu;
    memcpy(ent, val, vlen); memcpy(ent + vlen, &t, 4); memcpy(ent + vlen + 4, &own, 4); memcpy(ent + vlen + 8, &prio, 4);
    uint32_t one = 1;
    if (wr(h.data, ent, stride) || wr(E + l + 4, &one, 4)) return -5;
    return 1;
}
static void em_dump(const char *what, uint64_t E, int names) {
    if (!E) { L("tune: %s emitter none", what); return; }
    uint8_t on = 0; rd(E + EM_ON, &on, 1);
    struct { uint32_t cap, count; uint64_t data; } s, o;
    rd(E + EM_ST_LIST, &s, sizeof s); rd(E + EM_ON_LIST, &o, sizeof o);
    L("tune: %s E %llx vt %llx on %u playing %llx wanted %llx; station list %u/%u %llx, on list %u/%u %llx", what,
      (unsigned long long)E, (unsigned long long)r64(E), on, (unsigned long long)r64(E + EM_PLAYING),
      (unsigned long long)r64(E + EM_WANTED), s.count, s.cap, (unsigned long long)s.data, o.count, o.cap, (unsigned long long)o.data);
    for (uint32_t i = 0; s.data && i < s.count && i < 8; i++) {
        struct { uint64_t st; uint32_t t, owner; int32_t prio; uint8_t a, b; uint16_t pad; } e;
        if (rd(s.data + i * 0x18ull, &e, sizeof e)) break;
        char nm[64] = ""; if (names) game_station_name(e.st, nm, sizeof nm);
        L("tune:   st[%u] %llx \"%s\" t %u owner %x prio %d %u %u", i, (unsigned long long)e.st, nm, e.t, e.owner, e.prio, e.a, e.b);
    }
    for (uint32_t i = 0; o.data && i < o.count && i < 8; i++) {
        uint32_t e[5]; if (rd(o.data + i * 0x14ull, e, sizeof e)) break;
        L("tune:   on[%u] value %u t %u owner %x prio %d", i, e[0], e[1], e[2], (int32_t)e[3]);
    }
}
static uint64_t g_tw_E, g_tw_st; static double g_tw_until, g_tw_last; static uint64_t g_tw_prev[3];
void game_tune_diag(void) {
    if (!g_radio) { L("tune: no radio"); return; }
    uint8_t inv = 0, on = 0; rd(g_radio + R_IN_VEH, &inv, 1); rd(g_radio + R_ON, &on, 1);
    L("tune: veh %llx/%llx in %x radio on %u tuned %llx", (unsigned long long)r64(g_radio + R_VEH),
      (unsigned long long)r64(g_radio + 0xFA0), inv, on, (unsigned long long)game_tuned());
    em_dump("foot", ped_emitter(), 1);
    em_dump("vehicle", veh_emitter(1), 1);
}
// The wheel's stations, in wheel order: n names (tab separated) into out; returns the count, -1 none
int game_stations(char *out, size_t n, int *cur) {
    static uint64_t st[64];
    out[0] = 0; *cur = -1;
    uint32_t w = g_radio ? r32(g_radio + R_WHEEL) : 0;
    if (w < 1 || w > 64 || rd(g_radio + R_LIST, st, w * 8ull)) return -1;
    uint64_t tn = game_tuned(); size_t o = 0;
    for (uint32_t i = 0; i < w; i++) {
        static uint64_t c_st[64]; static char c_nm[64][48];   // a name lookup reads ~60 KB of the game: once per station
        if (c_st[i] != st[i]) {
            if (st[i] == g_station) snprintf(c_nm[i], sizeof c_nm[i], "The Vault");
            else if (game_station_name(st[i], c_nm[i], sizeof c_nm[i])) snprintf(c_nm[i], sizeof c_nm[i], "Station %u", i + 1);
            c_st[i] = st[i];
        }
        const char *nm = c_nm[i];
        if (st[i] == tn) *cur = (int)i;
        int m = snprintf(out + o, n - o, "%s%s", i ? "\t" : "", nm);
        if (m < 0 || (size_t)m >= n - o) break;
        o += m;
    }
    return (int)w;
}
// Tune the player's radio to wheel station idx (and switch it on). foot = 1: the on-foot radio when out of a vehicle.
// 0 ok (watched for 3 s in the log), < 0 failed.
static int foot_request(uint64_t E, uint64_t st, int on);
static int wheel_gate(int on);
int game_tune(int idx, int foot) {
    static uint64_t st[64];
    uint32_t w = g_radio ? r32(g_radio + R_WHEEL) : 0;
    if (w < 1 || w > 64 || idx < 0 || (uint32_t)idx >= w || rd(g_radio + R_LIST, st, w * 8ull) || !st[idx]) return -1;
    uint64_t E = player_emitter(foot, 1);
    if (!E) { L("tune: no emitter"); game_tune_diag(); return -2; }
    em_dump("before", E, 0);
    uint32_t v = 1;
    if (r64(E) == EM_PED_VT) {               // on foot: through the helper (works before headphones; game-owned lists)
        int r = foot_request(E, st[idx], 1);
        if (r == 0) wheel_gate(1);
        g_tw_E = E; g_tw_st = st[idx]; g_tw_until = now_s() + 3; g_tw_last = 0; memset(g_tw_prev, 0, sizeof g_tw_prev);
        return r < 0 ? -3 : 0;
    }
    int ro = req_top(E, EM_ON_LIST, &v, 4, 0x14, 4), rs = req_top(E, EM_ST_LIST, &st[idx], 8, 0x18, 4);
    L("tune: %d %llx -> E %llx: on %d station %d", idx, (unsigned long long)st[idx], (unsigned long long)E, ro, rs);
    g_tw_E = E; g_tw_st = st[idx]; g_tw_until = now_s() + 3; g_tw_last = 0; memset(g_tw_prev, 0, sizeof g_tw_prev);
    return rs < 0 ? -3 : 0;
}
void game_tune_tick(void) {
    if (!g_tw_E) return;
    double t = now_s();
    if (t > g_tw_until) { em_dump("after", g_tw_E, 0); g_tw_E = 0; return; }
    if (t - g_tw_last < 0.05) return;
    g_tw_last = t;
    uint64_t c[3] = { r64(g_tw_E + EM_WANTED), r64(g_tw_E + EM_PLAYING), game_tuned() };
    if (memcmp(c, g_tw_prev, sizeof c)) {
        uint8_t on = 0, ron = 0; rd(g_tw_E + EM_ON, &on, 1); rd(g_radio + R_ON, &ron, 1);
        L("tune: +%.2fs wanted %llx playing %llx tuned %llx (%s) on %u radio %u", 3 - (g_tw_until - t), (unsigned long long)c[0],
          (unsigned long long)c[1], (unsigned long long)c[2], c[2] == g_tw_st ? "ok" : "not yet", on, ron);
        memcpy(g_tw_prev, c, sizeof c);
    }
}
// The on-foot radio on (1) / off (2): its on/off request's top entry. 0 ok, < 0 failed (watched like a tune).
static int foot_request(uint64_t E, uint64_t st, int on);
static int wheel_gate(int on);
int game_foot_radio(int on) {
    uint64_t E = g_radio ? ped_emitter() : 0;
    if (!E) return -2;
    em_dump("foot before", E, 0);
    uint64_t st = r64(E + EM_PLAYING);          // keep its station; none yet: the first on the wheel
    if (!st) st = r64(E + EM_WANTED);
    if (!st) { uint64_t w0 = 0; rd(g_radio + R_LIST, &w0, 8); st = w0; }
    int r = foot_request(E, st, on);
    if (r == 0) wheel_gate(on);
    g_tw_E = E; g_tw_st = st; g_tw_until = now_s() + 3; g_tw_last = 0; memset(g_tw_prev, 0, sizeof g_tw_prev);
    return r < 0 ? -3 : 0;
}

// ---- the on-foot radio without headphones ----
// Before the player has used headphones, the on-foot radio's station list has no storage, and only the game can allocate
// it. A helper in the code segment's page padding takes the on-foot radio's per-update method (vtable 0xA750D40 slot
// +0x80 = 0x978E40, called from the emitter update at 0x1242382 with rdi = E): it calls the original, then, if our
// mailbox (bss slack) holds a new request for this E, adds our station request and power request with the game's own
// inserts (0x3649680 station, 0x3647A00 power: list in rdi, clear in sil, the entry by value at [rsp]; see the native
// callers at 0x6ED1101 / 0x9793CE), so the game allocates them, on its own thread. Owner FOOT_OWNER replaces our earlier
// entries; priority 11 beats the game's latched prio-10 off (no headphones item, 0x978F47).
// Source: scratch/footcave/cave.s (assembled at FOOT_CAVE).
#define FOOT_SLOT    (EM_PED_VT + 0x80)
#define FOOT_ORIG    0x978E40ull
#define FOOT_CAVE    0x936BC00ull      // page padding after the code segment (BLANK_CAVE's page; others use ..0x936B8FF)
#define FOOT_MB      0xEBC6E80ull      // mailbox, bss slack after BLANK_VAR: {u64 E, u32 seq, u32 ack, station entry 0x18, power entry 0x14}
#define FOOT_OWNER   0x46460001u
#define FOOT_PRIO    11
static const uint8_t FOOT_CODE[] = { 0x53, 0x48, 0x89, 0xFB, 0xE8, 0x37, 0xD2, 0x60, 0xF7, 0x8B, 0x05, 0x79, 0xB2, 0x85, 0x05, 0x3B, 0x05, 0x77, 0xB2, 0x85, 0x05, 0x74, 0x7D, 0x48, 0x3B, 0x1D, 0x62, 0xB2, 0x85, 0x05, 0x75, 0x74, 0x48, 0x83, 0xEC, 0x20, 0x48, 0x8B, 0x05, 0x65, 0xB2, 0x85, 0x05, 0x48, 0x89, 0x04, 0x24, 0x48, 0x8B, 0x05, 0x62, 0xB2, 0x85, 0x05, 0x48, 0x89, 0x44, 0x24, 0x08, 0x48, 0x8B, 0x05, 0x5E, 0xB2, 0x85, 0x05, 0x48, 0x89, 0x44, 0x24, 0x10, 0x48, 0x8D, 0xBB, 0x90, 0x02, 0x00, 0x00, 0x31, 0xF6, 0xE8, 0x2B, 0xDA, 0x2D, 0xFA, 0x48, 0x8B, 0x05, 0x4C, 0xB2, 0x85, 0x05, 0x48, 0x89, 0x04, 0x24, 0x48, 0x8B, 0x05, 0x49, 0xB2, 0x85, 0x05, 0x48, 0x89, 0x44, 0x24, 0x08, 0x8B, 0x05, 0x46, 0xB2, 0x85, 0x05, 0x89, 0x44, 0x24, 0x10, 0x48, 0x8D, 0xBB, 0xB0, 0x02, 0x00, 0x00, 0x31, 0xF6, 0xE8, 0x7C, 0xBD, 0x2D, 0xFA, 0x48, 0x83, 0xC4, 0x20, 0x8B, 0x05, 0xFA, 0xB1, 0x85, 0x05, 0x89, 0x05, 0xF8, 0xB1, 0x85, 0x05, 0x5B, 0xC3 };
static int g_foot_in;
static uint32_t g_foot_seq;
static int foot_hook(void) {             // 0 in
    if (g_foot_in) return 0;
    uint64_t cur = 0;
    if (code_rw(FOOT_SLOT, &cur, 8, 0)) { L("foot radio: vtable unreadable"); return -1; }
    if (cur != FOOT_ORIG && cur != FOOT_CAVE) { L("foot radio: slot holds %llx (not the game's): not hooked", (unsigned long long)cur); return -1; }
    uint8_t have[sizeof FOOT_CODE];
    if (code_rw(FOOT_CAVE, have, sizeof have, 0)) { L("foot radio: cave area unreadable"); return -1; }
    if (memcmp(have, FOOT_CODE, sizeof have)) {
        for (size_t i = 0; i < sizeof have; i++) if (have[i]) { L("foot radio: cave area not free"); return -1; }
        uint8_t mb[0x40];
        if (rd(FOOT_MB, mb, sizeof mb)) { L("foot radio: mailbox unreadable"); return -1; }
        for (size_t i = 0; i < sizeof mb; i++) if (mb[i]) { L("foot radio: mailbox area not free"); return -1; }
        if (code_rw(FOOT_CAVE, (void *)FOOT_CODE, sizeof FOOT_CODE, 1) || code_rw(FOOT_CAVE, have, sizeof have, 0) || memcmp(have, FOOT_CODE, sizeof have)) {
            L("foot radio: cave write failed"); return -1; }
    } else {
        uint32_t sa[2]; if (!rd(FOOT_MB + 8, sa, 8)) g_foot_seq = sa[0] > sa[1] ? sa[0] : sa[1];   // an earlier run's
    }
    if (cur != FOOT_CAVE) { uint64_t n = FOOT_CAVE; if (code_rw(FOOT_SLOT, &n, 8, 1)) { L("foot radio: vtable write failed"); return -1; } }
    g_foot_in = 1;
    L("foot radio: helper in (slot %llx -> %llx, mailbox %llx)", (unsigned long long)FOOT_SLOT, (unsigned long long)FOOT_CAVE, (unsigned long long)FOOT_MB);
    return 0;
}
static void foot_unhook(void) {
    uint64_t cur = 0;
    if (!g_foot_in || code_rw(FOOT_SLOT, &cur, 8, 0)) return;
    if (cur == FOOT_CAVE) { uint64_t o = FOOT_ORIG; code_rw(FOOT_SLOT, &o, 8, 1); }
    g_foot_in = 0;
    L("foot radio: helper out");
}
// Our request (on = 1 / off = 2 with station st) for the on-foot radio E, applied by the helper on the game's next update.
static int foot_request(uint64_t E, uint64_t st, int on) {
    if (foot_hook()) return -1;
    struct { uint64_t st; uint32_t t, owner; int32_t prio; uint8_t a, b; uint16_t pad; } se = { st, 0xFFFFFFFFu, FOOT_OWNER, FOOT_PRIO, 0, 0, 0 };
    struct { uint32_t v, t, owner; int32_t prio; uint8_t a, b; uint16_t pad; } pe = { on ? 1u : 2u, 0xFFFFFFFFu, FOOT_OWNER, FOOT_PRIO, 0, 0, 0 };
    uint32_t seq = ++g_foot_seq;
    if (wr(FOOT_MB, &E, 8) || wr(FOOT_MB + 0x10, &se, 0x18) || wr(FOOT_MB + 0x28, &pe, 0x14) || wr(FOOT_MB + 8, &seq, 4)) return -2;
    for (int i = 0; i < 40; i++) {           // acknowledged within a few frames
        struct timespec ts = { 0, 5000000 }; nanosleep(&ts, NULL);
        if (r32(FOOT_MB + 0xC) == seq) { L("foot radio: request %u (%s, station %llx) applied", seq, on ? "on" : "off", (unsigned long long)st); return 0; }
    }
    L("foot radio: request %u not picked up in 200 ms (the on-foot radio is not updating?)", seq);
    return -3;
}

// ---- the on-foot station wheel without headphones ----
// The engine's action builder 0x637E6D0 adds the on-foot radio actions (0x585C293B wheel: hold d-pad left
// INPUT_PLAYER_MENU; 0x07C46049 on/off; 0xE6C15332 next station) only when the local ped's component 7 holds
// HeadphoneType = standard (0x6381060 / 0x638109D). The 36-byte guard after the component lookup is replaced in place
// with the same checks plus our flag: flag set -> straight to the three adds (0x63810A7); flag 0 -> the original
// exits and the native lookup with the same rax/edx. Notes: scratch/wheel-gate-re.md.
#define WG_SITE      0x6380FFEull
#define WG_FLAG      (FOOT_MB + 0x3C)  // u8, first byte after the mailbox's power entry
static const uint8_t WG_ORIG[36] = {
    0x48, 0x85, 0xC0, 0x0F, 0x84, 0xEC, 0x00, 0x00, 0x00,            // test rax, rax; je 0x63810F3
    0x83, 0xB8, 0x54, 0x01, 0x00, 0x00, 0x00, 0x0F, 0x84, 0xDF, 0x00, 0x00, 0x00,   // cmp [rax+0x154], 0; je
    0x8B, 0x90, 0xD0, 0x02, 0x00, 0x00, 0x85, 0xD2, 0x0F, 0x84, 0xD1, 0x00, 0x00, 0x00 };  // edx = [rax+0x2D0]; je
static const uint8_t WG_NEW[36] = {
    0x80, 0x3D, 0xB7, 0x5E, 0x84, 0x08, 0x00,                        // cmp byte [WG_FLAG], 0
    0x0F, 0x85, 0x9C, 0x00, 0x00, 0x00,                              // jne 0x63810A7 (the three adds)
    0x31, 0xD2, 0x48, 0x85, 0xC0, 0x74, 0x78,                        // xor edx, edx; test rax, rax; je 0x638108A
    0x39, 0x90, 0x54, 0x01, 0x00, 0x00, 0x74, 0x70,                  // cmp [rax+0x154], edx; je 0x638108A
    0x0B, 0x90, 0xD0, 0x02, 0x00, 0x00, 0x74, 0x68 };                // or edx, [rax+0x2D0]; je 0x638108A
static int g_wg_in;
static int wheel_gate(int on) {               // 0 ok; the guard stays in (with the flag 0 it is the original)
    uint8_t f = on ? 1 : 0;
    if (!on) { wr(WG_FLAG, &f, 1); if (g_wg_in) L("foot wheel: off"); return 0; }
    if (!g_wg_in) {
        uint8_t cur[36];
        if (code_rw(WG_SITE, cur, sizeof cur, 0)) { L("foot wheel: site unreadable"); return -1; }
        if (!memcmp(cur, WG_ORIG, sizeof cur)) {
            if (wr(WG_FLAG, &f, 1) || code_rw(WG_SITE, (void *)WG_NEW, sizeof WG_NEW, 1) ||
                code_rw(WG_SITE, cur, sizeof cur, 0) || memcmp(cur, WG_NEW, sizeof cur)) { L("foot wheel: guard write failed"); return -1; }
            L("foot wheel: guard in (%llx)", (unsigned long long)WG_SITE);
        } else if (memcmp(cur, WG_NEW, sizeof cur)) { L("foot wheel: unexpected bytes at %llx: not changed", (unsigned long long)WG_SITE); return -1; }
        g_wg_in = 1;
    }
    if (wr(WG_FLAG, &f, 1)) return -1;
    L("foot wheel: on (hold d-pad left; the game re-reads it when the on-foot actions are rebuilt)");
    return 0;
}
static void wheel_gate_out(void) {
    uint8_t z = 0, cur[36];
    if (!g_wg_in) return;
    wr(WG_FLAG, &z, 1);
    if (!code_rw(WG_SITE, cur, sizeof cur, 0) && !memcmp(cur, WG_NEW, sizeof cur)) code_rw(WG_SITE, (void *)WG_ORIG, sizeof WG_ORIG, 1);
    g_wg_in = 0;
    L("foot wheel: guard out");
}

// ---- a script native through FruitBasket's script-thread hook (phoned's nt.asm NCREQ block) ----
// Diagnostic for pedswap: handler fn(ctx) runs on the game's script thread; 0 ok (ret filled), < 0 failed.
#define NC_REQ   0xE7C2E40ull
#define NC_ARGC  0xE7C2E44ull
#define NC_FN    0xE7C2E48ull
#define NC_RET   0xE7C2E50ull
#define NC_ARGS  0xE7C2650ull
int game_native(uint64_t fn, int argc, const uint64_t *args, uint64_t ret[3]) {
    if (argc < 0 || argc > 16 || !fn) return -1;
    uint32_t r = r32(NC_REQ);
    if (r == 1 || r == 2) return -2;            // one in flight
    uint64_t z[3] = {0};
    if (wr(NC_RET, z, sizeof z) || (argc && wr(NC_ARGS, args, 8ull * argc)) || wr(NC_FN, &fn, 8)) return -3;
    uint32_t n = (uint32_t)argc, one = 1;
    if (wr(NC_ARGC, &n, 4) || wr(NC_REQ, &one, 4)) return -3;
    for (int i = 0; i < 100; i++) {
        struct timespec ts = { 0, 10000000 }; nanosleep(&ts, NULL);
        if (r32(NC_REQ) == 3) { rd(NC_RET, ret, 24); return 0; }
    }
    uint32_t zero = 0;
    if (r32(NC_REQ) == 1) wr(NC_REQ, &zero, 4);   // never picked up: withdraw it
    return -4;
}
