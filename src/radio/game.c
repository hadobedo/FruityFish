// game.c - FruityFish's view of GTA VI: the process, the radio object, our station, its wheel label, the wheel
// buttons and the icon.
// Copyright (C) 2026 hadobedo. GPL-3.0-or-later (see LICENSE).
//
// Mostly plain reads and writes of game data through the SDK's kernel_proc_copyin / copyout. One code cave (the
// song-line blank, 32 bytes in the code segment's page padding) is the only code change; it is taken out again on
// "stop". Addresses are runtime VAs (image at 0x400000) of PPSA38500 v01.002.001. Every "(game fact: ...)" below
// was checked in the game code; NOTES.md lists the function and instructions for each.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <sys/types.h>
#include <sys/stat.h>
#include <sys/mman.h>
#include <sys/sysctl.h>
#include <sys/time.h>
#include <sys/user.h>
#include <ps5/kernel.h>
#include "game.h"
#include "fb/fbcode.h"
#include "cover.h"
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
#define VAULT_HASH   0x914C61B6u    // The Vault (our station dump + RageForge catalog): story-locked, unlocked later in the game
#define MUDCLUB_HASH 0xFD094486u    // Thrillbilly Mud Club: hidden, with its own UI row (name + icon)
#define UNNAMED_HASH 0xBDB27099u    // an unnamed station in the game's data, never on the wheel (shares Radio On-U's track);
                                    // on the wheel with Mud Club's UI row it plays FruityMusic (tested 2026-12-10)
uint32_t g_donor = UNNAMED_HASH;    // our station's asset name hash (radio.txt station_hash=; the default falls back to
                                    // The Vault where the game lacks it or Mud Club's row)
#define VAULT_ICON   0x718DC4E912037335ull   // audio_mix_the_vault: the icon texture we paint (the phone app's art reads it too)
static uint64_t g_donor_as, g_row_lent, g_row_icon0; static uint8_t g_donor_f0; static uint32_t g_row_hash0;   // what setup changed (stop: back)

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
// Our data in the game (phoned's data space, fb_data_alloc: one block per game run, by tag): the song-line station
// (+0), the on-foot radio mailbox (+0x40, the wheel gate's flag at +0x7C), the on-foot mix policy (+0x80),
// two label buffers used in turn (+0x100,
// +0x1C0, 0xC0 each). Older builds kept these at fixed places in the page slack after the image's bss (OLD_*):
// still recognized there (a game started with an older build).
static uint64_t data_ptr(uint32_t off);
#define LBL_A        data_ptr(0x100)
#define LBL_B        data_ptr(0x1C0)
#define OLD_LBL_A    0xEBC6CC0ull
#define OLD_LBL_B    0xEBC6D80ull
#define IS_LBL(p)    ((p) && ((p) == LBL_A || (p) == LBL_B || (p) == OLD_LBL_A || (p) == OLD_LBL_B))

// song line: "current track of a station" (rdi = station) returns NULL for ours
#define TRACK_FN     0x1F482B0ull   // (game fact: walks station +0x14 / +0x18 track objects; prologue below)
static uint64_t cave_at(int k, const char *tag, uint32_t len, uint64_t near);
#define BLANK_CAVE   cave_at(0, "fruitymusic.blank", 48, TRACK_FN)
#define OLD_BLANK_CAVE 0x936B5A0ull // (older builds: page padding after the code segment)
#define BLANK_VAR    data_ptr(0)    // u64: our station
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
#define TEX_BC1      0x47           // (game fact: the streamed-in station icons not in BC7 report 0x47; 256x256 = 32,768 bytes)
#define TEX_BC1S     0x48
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

// ---- code and data space from phoned (FruitBasket 0.2+, fb/fbcode.h) ----
// Code blocks come from phoned's pool (rel32 reach to near checked), never from fixed places in the eboot's padding;
// a new block holds ud2 (0f 0b). Code pages are execute-only: no cave reads data from a code block (data: data_ptr).
// Same tag, same address for the game's run (a restarted radio finds its caves). Asked again 10 s after a failure.
static uint64_t cave_at(int k, const char *tag, uint32_t len, uint64_t near) {
    static uint64_t at[8]; static pid_t pid[8]; static double fail_t[8];
    if (g_pid <= 0 || k < 0 || k >= 8) return 0;
    if (pid[k] == g_pid && at[k]) return at[k];
    if (pid[k] == g_pid && now_s() - fail_t[k] < 10) return 0;
    int st = 0; uint64_t a = fb_code_alloc(tag, len, near, &st);
    pid[k] = g_pid; at[k] = a;
    if (a) L("code space: %s at %llx (%u bytes)", tag, (unsigned long long)a, len);
    else { fail_t[k] = now_s(); L("code space: %s: %s", tag, fb_code_err(st)); }
    return a;
}
static uint64_t data_ptr(uint32_t off) {
    static uint64_t at; static pid_t pid = -1; static double fail_t;
    if (g_pid <= 0) return 0;
    if (pid == g_pid && at) return at + off;
    if (pid == g_pid && now_s() - fail_t < 10) return 0;
    int st = 0; uint64_t a = fb_data_alloc("fruitymusic.data", 0x280, &st);
    pid = g_pid; at = a;
    if (a) L("data space: fruitymusic.data at %llx (0x280 bytes)", (unsigned long long)a);
    else { fail_t = now_s(); L("data space: %s", fb_code_err(st)); }
    return a ? a + off : 0;
}
static int blk_free(const uint8_t *b, size_t n) {   // a fresh block: ud2 (0f 0b) throughout (or zeros)
    int ud = 1, z = 1;
    for (size_t i = 0; i < n; i++) { if (b[i] != (i & 1 ? 0x0B : 0x0F)) ud = 0; if (b[i]) z = 0; }
    return ud || z;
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
        if (a && r32(a + AS_HASH) == g_donor) { st = list[i]; as = a; }
    }
    if (!st && g_donor == UNNAMED_HASH) { L("game: station %08x is not in the station list: The Vault instead", g_donor); g_donor = VAULT_HASH; return game_station_setup(); }
    if (!st) { L("game: station %08x is not in the station list", g_donor); return 0; }
    // a station without a UI row has no name or icon: lend it Mud Club's (hidden, so its row is unused)
    uint64_t rows = r64(g_radio + R_UI_ROWS); uint16_t rc = r16(g_radio + R_UI_COUNT); uint64_t mine = 0, mud = 0;
    for (uint16_t i = 0; rows && i < rc && i < 64; i++) {
        uint32_t h = r32(rows + i * 0x18ull);
        if (h == g_donor) mine = rows + i * 0x18ull;
        if (h == MUDCLUB_HASH) mud = rows + i * 0x18ull;
    }
    if (!mine && !mud && g_donor == UNNAMED_HASH) { L("game: no UI row to lend station %08x: The Vault instead", g_donor); g_donor = VAULT_HASH; return game_station_setup(); }
    if (!mine && g_donor != MUDCLUB_HASH && mud) {
        // its icon: The Vault's texture, not Mud Club's (FruitBasket paints its phone icon into radio_mudclub: our cover
        // replaced it, 2026-12-10)
        uint64_t ik = VAULT_ICON, i0 = r64(mud + 8);
        if (wr(mud + 8, &ik, 8) || wr(mud, &g_donor, 4)) { wr(mud + 8, &i0, 8); L("game: could not lend Mud Club's UI row"); return 0; }
        g_row_lent = mud; g_row_hash0 = MUDCLUB_HASH; g_row_icon0 = i0;
        L("game: station %08x gets Mud Club's UI row (%llx)", g_donor, (unsigned long long)mud);
    } else if (!mine && g_row_lent != mud) L("game: station %08x has no UI row (no name / icon)", g_donor);
    uint8_t f = 0, one = 1;
    if (rd(as + AS_FLAGS, &f, 1)) return 0;
    uint8_t nf = f;
    if ((f & 0xC) == 4) nf &= (uint8_t)~0x4;            // hidden, first kind (The Vault: story-locked)
    if ((f & 0x30) == 0x10) nf &= (uint8_t)~0x10;       // hidden, second kind (Mud Club and ~117 others)
    if (nf != f) {
        if (wr(as + AS_FLAGS, &nf, 1) || wr(g_radio + R_LIST_DIRTY, &one, 1)) { L("game: could not unhide station %08x", g_donor); return 0; }
        if (!g_donor_as) { g_donor_as = as; g_donor_f0 = f; }
        L("game: station %08x on the wheel (flags %02x -> %02x)", g_donor, f, nf);
    }
    if (st != g_station) L("game: our station = %08x %llx", g_donor, (unsigned long long)st);
    g_station = st;
    if (!strchr(g_skip, 'b')) blank_song_line(st);
    return st;
}

// ---- song line: blank for our station ----
// Cave: if (rdi == [var] && rdi) return NULL; else <the site's own first 7 bytes>, jmp site + 7 (var by imm64: data
// space). If another payload already put a jmp on the site, the cave chains to that jmp's target instead.
#define BH 26   // the cave's head; then the prologue + jmp (38 bytes) or the chain jmp (31)
static uint8_t g_site_orig[8];
static int g_blank_on;
static uint64_t g_blank_cave;

static int old_site_bytes(uint64_t cave, int h, const uint8_t s[8], uint8_t out[8]) {   // the site before the cave at
    uint8_t k[40];                                                                          // cave (head h) went in
    if (code_rw(cave, k, sizeof k, 0)) return -1;
    if (!memcmp(k + h, TRACK_PROLOGUE, 7) && k[h + 7] == 0xE9) { memcpy(out, TRACK_PROLOGUE, 7); out[7] = s[7]; return 0; }
    if (k[h] == 0xE9) {
        int32_t cr; memcpy(&cr, k + h + 1, 4);
        int32_t orel = (int32_t)(cave + h + 5 + (int64_t)cr - (TRACK_FN + 5));
        memcpy(out, s, 8); memcpy(out + 1, &orel, 4); return 0;
    }
    return -1;
}
static void blank_song_line(uint64_t st) {
    if (g_blank_on) return;
    uint64_t cave = BLANK_CAVE, var = BLANK_VAR;
    if (!cave || !var) { L("song line: no code / data space: not blanked"); return; }
    uint8_t s[8], c[48];
    if (wr(var, &st, 8)) { L("song line: var write failed"); return; }
    if (code_rw(TRACK_FN, s, 8, 0)) { L("song line: site unreadable"); return; }
    if (s[0] == 0xE9) {                       // an older build's cave (a fixed place): the site as it was before it
        int32_t rel; memcpy(&rel, s + 1, 4);
        if (TRACK_FN + 5 + (int64_t)rel == OLD_BLANK_CAVE) {
            uint8_t o[8];
            if (old_site_bytes(OLD_BLANK_CAVE, 20, s, o) || code_rw(TRACK_FN, o, 8, 1)) { L("song line: an older build's cave in: not changed"); return; }
            memcpy(s, o, 8);
            L("song line: an older build's cave taken out");
        }
    }
    static const uint8_t head[BH] = { 0x48, 0xB8, 0, 0, 0, 0, 0, 0, 0, 0,   // mov rax, imm64 var
                                      0x48, 0x8B, 0x00,                    // mov rax, [rax]
                                      0x48, 0x85, 0xC0, 0x74, 0x08,        // test rax, rax; je cont
                                      0x48, 0x39, 0xC7, 0x75, 0x03,        // cmp rdi, rax; jne cont
                                      0x31, 0xC0, 0xC3 };                  // xor eax, eax; ret
    memset(c, 0xCC, sizeof c);
    memcpy(c, head, sizeof head);
    memcpy(c + 2, &var, 8);
    size_t cn; int32_t r2;
    uint8_t site[8];
    memcpy(site, s, 8);
    if (s[0] == 0xE9) {                       // someone's jmp: chain to its target
        int32_t rel; memcpy(&rel, s + 1, 4);
        uint64_t old = TRACK_FN + 5 + (int64_t)rel;
        if (old == cave) {                    // an earlier run's: its cave tells what the site was
            if (old_site_bytes(cave, BH, s, g_site_orig)) return;
            g_blank_on = 1; g_blank_cave = cave;
            L("song line: blank already in");
            return;
        }
        c[BH] = 0xE9; r2 = (int32_t)(old - (cave + BH + 5)); memcpy(c + BH + 1, &r2, 4); cn = BH + 5;
        int32_t nrel = (int32_t)(cave - (TRACK_FN + 5)); memcpy(site + 1, &nrel, 4);
    } else if (!memcmp(s, TRACK_PROLOGUE, 7)) {
        memcpy(c + BH, TRACK_PROLOGUE, 7);
        c[BH + 7] = 0xE9; r2 = (int32_t)(TRACK_FN + 7 - (cave + BH + 12)); memcpy(c + BH + 8, &r2, 4); cn = BH + 12;
        int32_t nrel = (int32_t)(cave - (TRACK_FN + 5));
        site[0] = 0xE9; memcpy(site + 1, &nrel, 4); site[5] = 0x90; site[6] = 0x90;   // byte 7 stays
    } else { L("song line: unexpected site bytes %02x %02x %02x: not blanked", s[0], s[1], s[2]); return; }
    uint8_t cur[48];
    if (code_rw(cave, cur, sizeof cur, 0)) { L("song line: cave area unreadable"); return; }
    if (memcmp(cur, c, cn)) {
        if (!blk_free(cur, sizeof cur)) { L("song line: cave block holds something else"); return; }
        if (code_rw(cave, c, cn, 1) || code_rw(cave, cur, cn, 0) || memcmp(cur, c, cn)) { L("song line: cave write failed"); return; }
    }
    if (code_rw(TRACK_FN, site, 8, 1)) { L("song line: site write failed"); return; }   // one 8-byte write
    memcpy(g_site_orig, s, 8);
    g_blank_on = 1; g_blank_cave = cave;
    L("song line: blank in (site %llx -> cave %llx, %s)", (unsigned long long)TRACK_FN, (unsigned long long)cave,
      s[0] == 0xE9 ? "chained" : "own prologue");
}

static void unblank_song_line(void) {
    if (!g_blank_on) return;
    uint8_t s[8];
    if (!code_rw(TRACK_FN, s, 8, 0) && s[0] == 0xE9) {
        int32_t rel; memcpy(&rel, s + 1, 4);
        if (TRACK_FN + 5 + (int64_t)rel == g_blank_cave) {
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
    for (uint16_t i = 0; rows && i < n && i < 64; i++) if (r32(rows + i * 0x18ull) == g_donor) return rows + i * 0x18ull;
    return 0;
}
static int label_target(void) {             // 1 = g_txt is valid
    uint64_t vt = 0, str = 0;
    if (g_txt && !rd(g_txt, &vt, 8) && vt == TEXT_VT && !rd(g_txt + 8, &str, 8) &&
        (IS_LBL(str) || str == g_txt_orig)) return 1;
    if (g_txt) L("label: text object %llx changed: looking again", (unsigned long long)g_txt);
    g_txt = g_txt_orig = 0;
    uint64_t row = vault_row();
    uint32_t key = row ? r32(row + 4) : 0;
    uint64_t o = key ? text_find(key) : 0;
    if (!o || rd(o, &vt, 8) || vt != TEXT_VT || rd(o + 8, &str, 8) || !str) return 0;
    if (IS_LBL(str)) {                       // still ours from a run that did not restore it: its saved original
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
    uint64_t str = r64(g_txt + 8), la = LBL_A, lb = LBL_B;
    if (!la || !lb) return;                   // no data space (yet)
    if (str == la || str == lb) {
        static char cur[sizeof g_label];
        if (!rd(str, cur, sizeof cur) && !strncmp(cur, g_label, sizeof cur)) return;
    }
    uint64_t buf = str == la ? lb : la;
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
int game_car_power(int on);
void game_station_restore(void) {
    game_car_power(1);   // the vehicle's radio as the game had it
    game_mute_hook(0);
    wheel_gate_out();
    foot_unhook();
    unblank_song_line();
    uint64_t vt = 0, str = 0;
    if (g_txt && !rd(g_txt, &vt, 8) && vt == TEXT_VT && !rd(g_txt + 8, &str, 8) && IS_LBL(str)) {
        wr(g_txt + 8, &g_txt_orig, 8);
        L("label: the station's own name back");
    }
    g_label[0] = 0;
    g_txt = g_txt_orig = 0;
    if (g_donor != VAULT_HASH && g_donor_as) {          // a hidden donor: hidden again (The Vault stays: the story may have unlocked it)
        uint8_t one = 1;
        if (!wr(g_donor_as + AS_FLAGS, &g_donor_f0, 1)) { wr(g_radio + R_LIST_DIRTY, &one, 1); L("game: station %08x hidden again", g_donor); }
        g_donor_as = 0;
    }
    if (g_row_lent && r32(g_row_lent) == g_donor) { wr(g_row_lent, &g_row_hash0, 4); if (g_row_icon0) wr(g_row_lent + 8, &g_row_icon0, 8); L("game: Mud Club's UI row back"); }
    g_row_lent = 0;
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
static uint64_t icon_obj(uint64_t key) {   // an icon's catalog record (u16 +6: its slot, 0 = not loaded), else 0
    if (!key) return 0;
    uint32_t b = (uint32_t)(key & 0xFFF);
    uint64_t bucket = r64(ICON_BUCKETS + b * 8ull), ent = 0;
    uint16_t cnt = r16(ICON_COUNTS + b * 2ull);
    for (uint16_t i = 0; bucket && i < cnt && i < 512 && !ent; i++) {
        uint64_t e = r64(bucket + i * 8ull);
        if ((e & ((1ull << 41) - 1)) == key >> 23) ent = e;
    }
    if (!ent) return 0;
    uint64_t page = r64(ICON_PAGES + ((ent >> 41) & 0xFF) * 8);
    return page ? r64(page) + (ent >> 49) * 8 : 0;
}
static uint64_t icon_texture_f(uint64_t key, uint8_t *fmt_out);
static uint64_t icon_texture(uint64_t key) { uint8_t f = 0; uint64_t t = icon_texture_f(key, &f); return f == TEX_BC7 ? t : 0; }
// a 256x256 icon texture by its key (BC7, or BC1: some stations' icons are), else 0
static uint64_t icon_texture_f(uint64_t key, uint8_t *fmt_out) {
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
    uint16_t slot = r16(obj + 6);   // 0: the icon isn't loaded (slots[0] is the free list's marker: it held another
    if (!slot) return 0;            // texture, FruitBasket's phone icon, which got our cover, 2026-12-10)
    uint64_t tex = r64(slots + ((uint64_t)slot << 4));
    uint16_t wh[2] = { 0, 0 }; uint8_t fmt = 0;
    if (!tex || r64(tex) != TEX_VTABLE || rd(tex + 0x38, wh, 4) || rd(tex + 0x3F, &fmt, 1) ||
        wh[0] != 256 || wh[1] != 256 || (fmt != TEX_BC7 && fmt != TEX_BC1 && fmt != TEX_BC1S)) return 0;
    *fmt_out = fmt;
    return tex;
}
static uint64_t vault_texture(void) { uint64_t row = vault_row(); return row ? icon_texture(r64(row + 8)) : 0; }
static uint64_t station_texture_f(uint64_t st, uint8_t *fmt) {     // a station's wheel icon (its UI row by the asset's name hash)
    uint32_t h = r32(station_asset(st) + AS_HASH);
    uint64_t rows = g_radio ? r64(g_radio + R_UI_ROWS) : 0;
    uint16_t c = g_radio ? r16(g_radio + R_UI_COUNT) : 0;
    for (uint16_t i = 0; h && rows && i < c && i < 256; i++)
        if (r32(rows + i * 0x18ull) == h) return icon_texture_f(r64(rows + i * 0x18ull + 8), fmt);
    return 0;
}
// a station's icon as BC7 (ours is a BC7 texture): BC1 converted (cover.c). 0 ok, -1 not loaded
static int station_icon(uint64_t st, uint8_t *out) {
    uint8_t f = 0; uint64_t tx = station_texture_f(st, &f), px = tx ? r64(tx + 0x18) : 0;
    if (!px) return -1;
    if (f == TEX_BC7) return rd(px, out, ICON_BYTES) ? -1 : 0;
    static uint8_t bc1[ICON_BYTES / 2];
    if (rd(px, bc1, sizeof bc1)) return -1;
    cover_bc1_to_bc7(bc1, out);
    return 0;
}

static uint8_t g_orig[ICON_BYTES], g_ours[ICON_BYTES], g_stn[ICON_BYTES];
static int g_have_orig, g_ours_on;
static uint64_t g_icon_st, g_stn_of;         // pocket radio: show this station's icon (copied in g_stn) in our texture
static int g_stn_in;                         // g_stn is in the texture now
static uint8_t g_fb[ICON_BYTES]; static int g_fb_on, g_stn_fb;   // the plain radio picture; g_stn holds it (retry the real one)
void game_icon_fallback(const uint8_t *bc7) { memcpy(g_fb, bc7, ICON_BYTES); g_fb_on = 1; }
static uint64_t g_pix;                       // the texture's pixel memory as last seen

static void save_original(const uint8_t *cur) {
    FILE *f = fopen(ICON_BACKUP, "rb");      // a backup from an earlier run is the real one (this may be our cover)
    if (f) { g_have_orig = fread(g_orig, 1, ICON_BYTES, f) == ICON_BYTES; fclose(f); }
    if (g_have_orig) return;
    memcpy(g_orig, cur, ICON_BYTES); g_have_orig = 1;
    if ((f = fopen(ICON_BACKUP, "wb"))) { fwrite(g_orig, 1, ICON_BYTES, f); fclose(f); }
}

// Station icons: the game keeps only some loaded (the radio wheel loads them all while it is open). Each one seen
// loaded is saved as DATA_DIR/icons/<asset name hash>.bc7 (the console's own copy of the game's texture) for later.
static int icon_cache_load(uint32_t h, uint8_t *out) {
    char p[96]; snprintf(p, sizeof p, DATA_DIR "/icons/%08x.bc7", h);
    FILE *f = h ? fopen(p, "rb") : NULL; if (!f) return -1;
    size_t n = fread(out, 1, ICON_BYTES, f); fclose(f);
    return n == ICON_BYTES ? 0 : -1;
}
static void icon_cache_tick(void) {          // ~1 s: save the wheel stations' loaded icons not saved yet
    static uint32_t saved[64]; static int nsaved, dir_ok; static double last;
    double t = now_s(); if (t - last < 2.0) return; last = t;
    uint32_t w = g_radio ? r32(g_radio + R_WHEEL) : 0; static uint64_t st[64]; static uint8_t buf[ICON_BYTES];
    if (w < 1 || w > 64 || rd(g_radio + R_LIST, st, w * 8ull)) return;
    for (uint32_t i = 0; i < w; i++) {
        if (!st[i] || st[i] == g_station) continue;
        uint32_t h = r32(station_asset(st[i]) + AS_HASH); int k;
        for (k = 0; k < nsaved && saved[k] != h; k++) {}
        if (!h || k < nsaved) continue;
        char p[96]; snprintf(p, sizeof p, DATA_DIR "/icons/%08x.bc7", h);
        FILE *f = fopen(p, "rb"); if (f) { fclose(f); if (nsaved < 64) saved[nsaved++] = h; continue; }
        if (station_icon(st[i], buf)) continue;
        if (!dir_ok) { mkdir(DATA_DIR "/icons", 0777); dir_ok = 1; }
        if (!(f = fopen(p, "wb"))) continue;
        size_t n = fwrite(buf, 1, ICON_BYTES, f); fclose(f);
        if (n == ICON_BYTES) { if (nsaved < 64) saved[nsaved++] = h; L("icon: saved station %08x's icon", h); } else remove(p);
    }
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
    icon_cache_tick();
    if (stn && (g_stn_of != g_icon_st || g_stn_fb)) {   // (a fallback: the station's own icon may have loaded since)
        if (!station_icon(g_icon_st, g_stn)) { g_stn_of = g_icon_st; g_stn_fb = 0; }
        else if (g_stn_of != g_icon_st && !icon_cache_load(r32(station_asset(g_icon_st) + AS_HASH), g_stn)) {
            g_stn_of = g_icon_st; g_stn_fb = 1;   // (the saved copy; still try the live one)
            L("icon: station %llx's icon from the saved copy", (unsigned long long)g_icon_st);
        }
        else if (g_fb_on && g_stn_of != g_icon_st) { memcpy(g_stn, g_fb, ICON_BYTES); g_stn_of = g_icon_st; g_stn_fb = 1;
                                                     L("icon: station %llx's icon is not loaded: the plain radio picture", (unsigned long long)g_icon_st); }
        else if (!g_fb_on) stn = 0;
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
int game_icon_due(void) {                   // the station to show changed: once per change (not each 0.1 s on a failed icon)
    static uint64_t last = 1; uint64_t k = g_wheel_seen ? last : g_icon_st;
    if (k == last) return 0;
    last = k; return 1;
}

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
    if (st != c_st) { c_st = st; game_station_name(st, c_name, sizeof c_name); c_id = 0; c_ti[0] = c_ar[0] = 0; }
    uint64_t t = station_track(st);
    if (!t) {                                       // between two tracks: the station, its last song, no time
        snprintf(station, sn, "%s", c_name); snprintf(title, tn, "%s", c_ti); snprintf(artist, an, "%s", c_ar);
        *el_ms = -1; *len_ms = -1; return 0;
    }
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
// slot goes to a cave that calls Read, then zeros what it copied when the decoder is one of its immediates: the
// TV gets silence, the ring keeps the audio (the controller's copy reads it). One 8-byte write puts it in or out.
#define DEC_VT_READ  0xA7959F0ull   // (game fact: decoder vtable 0xA7959A0 +0x50, the only reference to Read)
#define DEC_READ     0x8790A20ull
#define MUTE_ROOM    0xD0u          // the cave's block (phoned's code space). Code pages are execute-only: the cave must never READ from here
#define MUTE_CAVE    cave_at(1, "fruitymusic.mute", MUTE_ROOM, DEC_READ)
#define OLD_MUTE_CAVE 0x936B780ull  // (older builds: page padding after the code segment)
#define MUTE_N       GAME_MUTE_DECODERS // (a list kept in this padding faulted the game, SYSTEM_XO_VIOLATION, 2026-12-10):
                                    // the muted decoders are immediates in the cave's own instructions, rewritten in place
// cave: push rbx/r12/r13; rbx = this; r12 = out; call Read; count <= 0: out; then per decoder "mov rcx, imm64; cmp rcx,
// rbx; je Z" (10 x 15 bytes, Z in the middle so every je is rel8); Z zeros 2 x count bytes of out; pop; ret
static uint8_t  g_mc[MUTE_ROOM]; static unsigned g_mc_n, g_mc_imm[MUTE_N];
static void mute_build(void) {
    uint8_t *c = g_mc; unsigned n = 0, jz[MUTE_N], jle, jskip, jout, z, c2, out;
#define B(...) do { const uint8_t t_[] = { __VA_ARGS__ }; memcpy(c + n, t_, sizeof t_); n += sizeof t_; } while (0)
    memset(g_mc, 0, sizeof g_mc);
    B(0x53, 0x41, 0x54, 0x41, 0x55, 0x48, 0x89, 0xFB, 0x49, 0x89, 0xF4);           // push rbx, r12, r13; rbx = rdi; r12 = rsi
    B(0xE8, 0, 0, 0, 0); { int32_t r = (int32_t)(DEC_READ - (MUTE_CAVE + n)); memcpy(c + n - 4, &r, 4); }   // call Read
    B(0x85, 0xC0, 0x0F, 0x8E, 0, 0, 0, 0); jle = n;                                // test eax, eax; jle out (rel32)
    for (int i = 0; i < MUTE_N; i++) {
        if (i == MUTE_N / 2) {
            B(0xEB, 0); jskip = n;                                                 // jmp C2
            z = n;                                                                 // Z: mov r13d, eax; mov rdi, r12; lea ecx,
            B(0x41, 0x89, 0xC5, 0x4C, 0x89, 0xE7, 0x8D, 0x0C, 0x00, 0x31, 0xC0, 0xF3, 0xAA, 0x44, 0x89, 0xE8);   // [rax+rax];
            B(0xEB, 0); jout = n;                                                  // xor eax, eax; rep stosb; mov eax, r13d; jmp out
            c2 = n;
        }
        B(0x48, 0xB9); g_mc_imm[i] = n; B(0, 0, 0, 0, 0, 0, 0, 0);                 // mov rcx, imm64
        B(0x48, 0x39, 0xD9, 0x74, 0); jz[i] = n;                                   // cmp rcx, rbx; je Z
    }
    out = n;
    B(0x41, 0x5D, 0x41, 0x5C, 0x5B, 0xC3);                                         // pop r13, r12, rbx; ret
#undef B
    { int32_t r = (int32_t)(out - jle); memcpy(c + jle - 4, &r, 4); }
    c[jskip - 1] = (uint8_t)(int8_t)(c2 - jskip); c[jout - 1] = (uint8_t)(int8_t)(out - jout);
    for (int i = 0; i < MUTE_N; i++) { int d = (int)z - (int)jz[i]; c[jz[i] - 1] = (uint8_t)(int8_t)d; if (d < -128 || d > 127) n = MUTE_ROOM + 1; }
    g_mc_n = n;
}
static int g_mute_on;
static uint64_t g_mute_have[MUTE_N], g_mute_cave;
int game_mute_hook(int on) {        // 0 ok (in / out), -1 not done
    if (on && strchr(g_skip, 'm')) return -1;
    uint64_t cur = 0;
    if (code_rw(DEC_VT_READ, &cur, 8, 0)) { L("tv mute: vtable unreadable"); return -1; }
    if (!on) {
        if (cur == g_mute_cave || cur == OLD_MUTE_CAVE) { uint64_t o = DEC_READ; if (code_rw(DEC_VT_READ, &o, 8, 1)) { L("tv mute: restore failed"); return -1; } }
        if (g_mute_on) { uint64_t z[MUTE_N] = {0}; game_mute_write(z); L("tv mute: hook out"); }
        g_mute_on = 0;
        return 0;
    }
    uint64_t cave = MUTE_CAVE;
    if (!cave) { L("tv mute: no code space: not hooked"); return -1; }
    g_mute_cave = cave;
    if (cur != DEC_READ && cur != cave && cur != OLD_MUTE_CAVE) { L("tv mute: Read slot holds %llx (someone else's): not hooked", (unsigned long long)cur); return -1; }
    mute_build();
    if (g_mc_n > MUTE_ROOM) { L("tv mute: cave too big (%u)", g_mc_n); return -1; }
    uint8_t have[MUTE_ROOM];
    if (code_rw(cave, have, sizeof have, 0)) { L("tv mute: cave area unreadable"); return -1; }
    int ours = !memcmp(have, g_mc, g_mc_imm[0]);     // (ours: the same prologue; the decoders get rewritten)
    if (!ours && !blk_free(have, sizeof have)) { L("tv mute: cave block holds something else"); return -1; }
    if (code_rw(cave, g_mc, g_mc_n, 1) || code_rw(cave, have, g_mc_n, 0) || memcmp(have, g_mc, g_mc_n)) { L("tv mute: cave write failed"); return -1; }
    memset(g_mute_have, 0, sizeof g_mute_have);
    if (cur != cave) { uint64_t n = cave; if (code_rw(DEC_VT_READ, &n, 8, 1)) { L("tv mute: vtable write failed"); return -1; } }
    g_mute_on = 1;
    L("tv mute: hook in (decoder Read -> cave %llx, %u bytes, %d decoders as immediates)", (unsigned long long)cave, g_mc_n, MUTE_N);
    return 0;
}
uint64_t game_mute_list_addr(void) { return g_mute_on ? g_mute_cave : 0; }   // (non-zero: the hook is in)
int game_mute_write(const uint64_t *list) {   // each changed immediate written alone (a torn one
    if (!g_mute_on && list[0]) return -1;     // mutes or misses one Read, nothing worse)
    for (int i = 0; i < MUTE_N; i++) if (list[i] != g_mute_have[i]) {
        if (code_rw(g_mute_cave + g_mc_imm[i], (void *)&list[i], 8, 1)) return -1;
        g_mute_have[i] = list[i];
    }
    return 0;
}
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
    if (inv & 1) { uint64_t V = veh_emitter(log); if (V) return V; }   // in a vehicle: its radio (the on-foot one can be
    if (E && (on || (foot && !(inv & 1)))) return E;                   // on too, pre-tuned: it follows, see game_prearm)
    return 0;
}
uint64_t game_car_station(void) {   // in a vehicle: the station its radio wants (0: none / not known)
    uint8_t inv = 0; if (!g_radio || rd(g_radio + R_IN_VEH, &inv, 1) || !(inv & 1)) return 0;
    uint64_t V = veh_emitter(0); if (!V) return 0;
    uint8_t on = 0; rd(V + EM_ON, &on, 1); if (!on) return 0;
    uint64_t w = r64(V + EM_WANTED); return w ? w : r64(V + EM_PLAYING);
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
            if (st[i] == g_station) snprintf(c_nm[i], sizeof c_nm[i], "%s", APP_NAME);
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
// The game's audio levels (Settings > Audio, 0..10): Media scales the radio (every station, car and on foot) and the
// TV; Overall scales everything. The settings struct is what the menu shows and saves; the .bss copy (written by the
// settings listener 0x2FAE7D0 on a change) is what the engine reads each frame: a write goes to both
// (docs: scratch/radio-volume-re.md; checked live 2026-12-10: the Media slider moved both)
#define SET_OBJ     0xEB6F510ull   // [[it]+8]: the settings object U ([[U]+0x50] == SET_VT50)
#define SET_VT50    0x212B6B0ull
#define U_OVERALL   0x834
#define U_MEDIA     0x848
#define LVL_MEDIA   0xB27A094ull
#define LVL_OVERALL 0xB27A0A8ull   // (the listener's array: sfx, media, dialogue, music, ui, audio description, overall)

// The game's post-mix radio gain, in dB. See NOTES.md for the category and Media slider paths.
#define RADIO_MIX_CAT  0xB1A5E90ull
#define MIX_CAT_COUNT  0xEB99768ull
#define MIX_CAT_LEVELS 0xE1548D0ull
#define MIX_SETTINGS   0xB2767B8ull
#define MIX_MODIFIERS  0xE1B0408ull

static uint64_t media_mix_gain(int radio_index) {
    uint64_t scene = r64(MIX_SETTINGS), patches[16][2];
    if (!scene || rd(scene + 0xd8, patches, sizeof patches)) return 0;
    for (int i = 0; i < 16; i++) {
        uint64_t patch = patches[i][0];
        uint64_t asset = patch ? r64(patch + 0x20) : 0;
        if (!asset || r32(asset + 0x19) != 0xc63ceff9u) continue;   // Media slider's mixer variable
        uint32_t n = r32(patch + 0x14);
        uint64_t entries = r64(patch + 0x18);
        if (!entries || !n || n > 16) return 0;
        for (uint32_t k = 0; k < n; k++) {
            uint64_t mod = r64(entries + k * 0x68ull);
            uint16_t index, slot;
            if (!mod || rd(mod + 0x92, &index, 2) || index != radio_index || r32(mod) != 0) continue;
            if (rd(mod + 0x8c, &slot, 2)) return 0;
            uint64_t pool = r64(MIX_MODIFIERS), levels = pool ? r64(pool + 8) : 0;
            return levels && slot < r32(pool + 0x20) ? levels + slot * 0x24ull : 0;
        }
    }
    return 0;
}

// Speaker thread only. Refresh the addresses when the game rebuilds its mixer.
int game_radio_duck(float *gain) {
    static uint64_t radio_db, media_gain;
    static double refreshed;
    double now = now_s();
    if (now - refreshed >= 1.0) {
        refreshed = now;
        radio_db = media_gain = 0;
        uint64_t cat = r64(RADIO_MIX_CAT), levels = r64(MIX_CAT_LEVELS);
        uint32_t n = r32(MIX_CAT_COUNT);
        int16_t ids[2];   // parent (radio), in-world radio category
        if (!cat || !levels || r32(cat + 0xd4) != 0x9b60b77eu || rd(cat + 0x108, ids, sizeof ids) ||
            ids[0] < 0 || ids[1] < 0 || (uint32_t)ids[0] >= n || (uint32_t)ids[1] >= n) return -1;
        radio_db = levels + ids[1] * 0x70ull;
        media_gain = media_mix_gain(ids[0]);
    }
    float db, media = 1.0f;
    if (!radio_db || rd(radio_db, &db, sizeof db) || !(db >= -200.0f && db <= 40.0f)) return -1;
    if (media_gain) {
        if (rd(media_gain, &media, sizeof media) || !(media > 0.00001f && media <= 1.0f)) return -1;
    } else if (r32(LVL_MEDIA) != 10 || r32(LVL_OVERALL) != 10) return -1;
    // The in-world category and its parents total -17 dB before any mix patches. The speaker's
    // existing trim and volume settings cover the nominal level and the sliders.
    *gain = fminf(1.0f, powf(10.0f, (db + 17.0f) / 20.0f) / media);
    return 0;
}

static uint64_t settings_obj(void) {
    uint64_t p = r64(SET_OBJ), u = p ? r64(p + 8) : 0, vt = u ? r64(u) : 0;
    return vt && r64(vt + 0x50) == SET_VT50 ? u : 0;
}
int game_media(int *media, int *overall) {
    uint64_t u = settings_obj(); if (!u) return -1;
    uint32_t m = r32(u + U_MEDIA), o = r32(u + U_OVERALL);
    if (m > 10 || o > 10) return -1;
    *media = (int)m; *overall = (int)o; return 0;
}
int game_media_set(int v) {
    if (v < 0) v = 0; if (v > 10) v = 10;
    uint64_t u = settings_obj(); if (!u) return -1;
    uint32_t m = r32(u + U_MEDIA), x = (uint32_t)v;
    if (m > 10 || r32(LVL_MEDIA) != m) return -2;   // the listener has not copied the last change yet: not now
    return wr(u + U_MEDIA, &x, 4) || wr(LVL_MEDIA, &x, 4) ? -3 : 0;
}
int game_overall_set(int v) {   // the game's Overall level (every sound: the TV and, through spk_volume, the controller)
    if (v < 0) v = 0; if (v > 10) v = 10;
    uint64_t u = settings_obj(); if (!u) return -1;
    uint32_t o = r32(u + U_OVERALL), x = (uint32_t)v;
    if (o > 10 || r32(LVL_OVERALL) != o) return -2;   // the listener has not copied the last change yet: not now
    return wr(u + U_OVERALL, &x, 4) || wr(LVL_OVERALL, &x, 4) ? -3 : 0;
}
uint64_t game_wheel_station(int idx) {   // the wheel's station idx (0: none)
    uint32_t w = g_radio ? r32(g_radio + R_WHEEL) : 0;
    if (w < 1 || w > 64 || idx < 0 || (uint32_t)idx >= w) return 0;
    return r64(g_radio + R_LIST + idx * 8ull);
}
int game_prearm(uint64_t st, int veh);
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
// Source: scratch/caves/foot.s (position-independent; the imm64s 0x1111.. orig, 0x2222.. mailbox, 0x3333.. station
// insert, 0x4444.. power insert are filled in by foot_code).
#define FOOT_SLOT    (EM_PED_VT + 0x80)
#define FOOT_ORIG    0x978E40ull
#define FOOT_CAVE    cave_at(2, "fruitymusic.foot", 0xB0, 0)
#define OLD_FOOT_CAVE 0x936BC00ull     // (older builds: page padding after the code segment)
#define FOOT_MB      data_ptr(0x40)    // mailbox: {u64 E, u32 seq, u32 ack, station entry 0x18, power entry 0x14}
#define FOOT_ST_INS  0x3649680ull
#define FOOT_ON_INS  0x3647A00ull
#define FOOT_OWNER   0x46460001u
#define FOOT_PRIO    11
static const uint8_t FOOT_TPL[] = { 0x53, 0x41, 0x54, 0x48, 0x83, 0xEC, 0x28, 0x48, 0x89, 0xFB, 0x48, 0xB8, 0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0xFF, 0xD0, 0x49, 0xBC, 0x22, 0x22, 0x22, 0x22, 0x22, 0x22, 0x22, 0x22, 0x41, 0x8B, 0x44, 0x24, 0x08, 0x41, 0x3B, 0x44, 0x24, 0x0C, 0x74, 0x73, 0x49, 0x3B, 0x1C, 0x24, 0x75, 0x6D, 0x49, 0x8B, 0x44, 0x24, 0x10, 0x48, 0x89, 0x04, 0x24, 0x49, 0x8B, 0x44, 0x24, 0x18, 0x48, 0x89, 0x44, 0x24, 0x08, 0x49, 0x8B, 0x44, 0x24, 0x20, 0x48, 0x89, 0x44, 0x24, 0x10, 0x48, 0x8D, 0xBB, 0x90, 0x02, 0x00, 0x00, 0x31, 0xF6, 0x48, 0xB8, 0x33, 0x33, 0x33, 0x33, 0x33, 0x33, 0x33, 0x33, 0xFF, 0xD0, 0x49, 0x8B, 0x44, 0x24, 0x28, 0x48, 0x89, 0x04, 0x24, 0x49, 0x8B, 0x44, 0x24, 0x30, 0x48, 0x89, 0x44, 0x24, 0x08, 0x41, 0x8B, 0x44, 0x24, 0x38, 0x89, 0x44, 0x24, 0x10, 0x48, 0x8D, 0xBB, 0xB0, 0x02, 0x00, 0x00, 0x31, 0xF6, 0x48, 0xB8, 0x44, 0x44, 0x44, 0x44, 0x44, 0x44, 0x44, 0x44, 0xFF, 0xD0, 0x41, 0x8B, 0x44, 0x24, 0x08, 0x41, 0x89, 0x44, 0x24, 0x0C, 0x48, 0x83, 0xC4, 0x28, 0x41, 0x5C, 0x5B, 0xC3 };
static void foot_code(uint8_t *c, uint64_t mb) {
    memcpy(c, FOOT_TPL, sizeof FOOT_TPL);
    const uint64_t magic[4] = { 0x1111111111111111ull, 0x2222222222222222ull, 0x3333333333333333ull, 0x4444444444444444ull },
                   val[4] = { FOOT_ORIG, mb, FOOT_ST_INS, FOOT_ON_INS };
    for (size_t i = 0; i + 8 <= sizeof FOOT_TPL; i++)
        for (int k = 0; k < 4; k++) if (!memcmp(c + i, &magic[k], 8)) memcpy(c + i, &val[k], 8);
}
static int g_foot_in;
static uint32_t g_foot_seq;
static uint64_t g_foot_cave;
static int foot_hook(void) {             // 0 in
    if (g_foot_in) return 0;
    uint64_t cave = FOOT_CAVE, mb = FOOT_MB, cur = 0;
    if (!cave || !mb) { L("foot radio: no code / data space"); return -1; }
    if (code_rw(FOOT_SLOT, &cur, 8, 0)) { L("foot radio: vtable unreadable"); return -1; }
    if (cur != FOOT_ORIG && cur != cave && cur != OLD_FOOT_CAVE) { L("foot radio: slot holds %llx (not the game's): not hooked", (unsigned long long)cur); return -1; }
    uint8_t code[sizeof FOOT_TPL], have[sizeof FOOT_TPL];
    foot_code(code, mb);
    if (code_rw(cave, have, sizeof have, 0)) { L("foot radio: cave block unreadable"); return -1; }
    if (memcmp(have, code, sizeof have)) {
        if (!blk_free(have, sizeof have)) { L("foot radio: cave block holds something else"); return -1; }
        if (code_rw(cave, code, sizeof code, 1) || code_rw(cave, have, sizeof have, 0) || memcmp(have, code, sizeof have)) {
            L("foot radio: cave write failed"); return -1; }
    }
    uint32_t sa[2]; if (!rd(mb + 8, sa, 8)) g_foot_seq = sa[0] > sa[1] ? sa[0] : sa[1];   // an earlier run's (same block)
    if (cur != cave) { if (code_rw(FOOT_SLOT, &cave, 8, 1)) { L("foot radio: vtable write failed"); return -1; } }
    g_foot_in = 1; g_foot_cave = cave;
    L("foot radio: helper in (slot %llx -> %llx, mailbox %llx%s)", (unsigned long long)FOOT_SLOT, (unsigned long long)cave, (unsigned long long)mb,
      cur == OLD_FOOT_CAVE ? ", an older build's helper replaced" : "");
    return 0;
}
static void foot_unhook(void) {
    uint64_t cur = 0;
    if (!g_foot_in || code_rw(FOOT_SLOT, &cur, 8, 0)) return;
    if (cur == g_foot_cave || cur == OLD_FOOT_CAVE) { uint64_t o = FOOT_ORIG; code_rw(FOOT_SLOT, &o, 8, 1); }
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

// The powered ped emitter calls the local-player predicate here before starting the headphone mix scene. Returning
// false at this call alone makes the game fade out any active scene, like turning off the radio. Power stays on.
#define FOOT_MIX_CALL  0x979660ull
#define FOOT_MIX_LOCAL 0x4914E20ull
static const uint8_t foot_mix_orig[8] = { 0xE8, 0xBB, 0xB7, 0xF9, 0x03, 0x84, 0xC0, 0x0F };
static uint8_t g_foot_mix_call[8];
static uint64_t g_foot_mix_data, g_foot_mix_state;

static void foot_mix_code(uint8_t code[64], uint64_t data) {
    static const uint8_t tpl[64] = {
        0x48, 0xB8, 0, 0, 0, 0, 0, 0, 0, 0,             // movabs rax, policy address
        0x48, 0x8B, 0x00, 0x48, 0x85, 0xC0, 0x74, 0x1E, // mov rax, [rax]; test rax, rax; jz native
        0x81, 0xBF, 0x08, 0x02, 0, 0, 0, 0, 0, 0,       // cmp dword [rdi+0x208], FOOT_OWNER (resolved power owner)
        0x75, 0x09,                                        // jne station
        0x83, 0xBF, 0xF4, 0x03, 0, 0, 0xFF, 0x75, 0x15,   // cmp dword [rdi+0x3F4], -1; jne off (no headphones)
        0x48, 0x3B, 0x87, 0xC0, 0x01, 0, 0, 0x74, 0x0C,   // station: cmp rax, [rdi+0x1C0]; je off
        0x48, 0xB8, 0, 0, 0, 0, 0, 0, 0, 0, 0xFF, 0xE0,   // native: movabs rax, FOOT_MIX_LOCAL; jmp rax
        0x31, 0xC0, 0xC3, 0xCC                            // off: xor eax, eax; ret
    };
    const uint64_t local = FOOT_MIX_LOCAL;
    const uint32_t owner = FOOT_OWNER;
    memcpy(code, tpl, sizeof tpl);
    memcpy(code + 2, &data, sizeof data);
    memcpy(code + 24, &owner, sizeof owner);
    memcpy(code + 50, &local, sizeof local);
}

static int foot_mix_hook(void) {
    uint64_t data = data_ptr(0x80), cave = cave_at(5, "fruitymusic.footmix", 64, FOOT_MIX_CALL);
    if (!data || !cave) return -1;
    uint8_t code[64], have[64], cur[8];
    foot_mix_code(code, data);
    int32_t rel = (int32_t)(cave - (FOOT_MIX_CALL + 5));
    memcpy(g_foot_mix_call, foot_mix_orig, sizeof g_foot_mix_call);
    memcpy(g_foot_mix_call + 1, &rel, sizeof rel);
    if (code_rw(FOOT_MIX_CALL, cur, sizeof cur, 0) || code_rw(cave, have, sizeof have, 0)) {
        L("foot mix: call or helper unreadable"); return -1;
    }
    if (memcmp(cur, foot_mix_orig, sizeof cur) && memcmp(cur, g_foot_mix_call, sizeof cur)) {
        L("foot mix: unexpected call at %llx", (unsigned long long)FOOT_MIX_CALL); return -1;
    }
    if (memcmp(have, code, sizeof code) && (!blk_free(have, sizeof have) ||
        code_rw(cave, code, sizeof code, 1) || code_rw(cave, have, sizeof have, 0) || memcmp(have, code, sizeof have))) {
        L("foot mix: helper could not be installed"); return -1;
    }
    if (wr(data, &(uint64_t){0}, 8) || (memcmp(cur, g_foot_mix_call, sizeof cur) &&
        (code_rw(FOOT_MIX_CALL, g_foot_mix_call, sizeof cur, 1) || code_rw(FOOT_MIX_CALL, cur, sizeof cur, 0) ||
         memcmp(cur, g_foot_mix_call, sizeof cur)))) {
        L("foot mix: call could not be installed"); return -1;
    }
    g_foot_mix_data = data;
    L("foot mix: guard in (%llx -> %llx)", (unsigned long long)FOOT_MIX_CALL, (unsigned long long)cave);
    return 0;
}

void game_foot_mix(int on_foot, uint64_t speaker_station) {
    // 0: stock mix. 1: skip it for our power request without headphones. A station pointer also skips it
    // while the on-foot radio plays that station (ours, or a game station), including with headphones equipped.
    uint64_t state = on_foot ? (speaker_station ? speaker_station : 1) : 0;
    if (state == g_foot_mix_state) return;
    if (!g_foot_mix_data) {
        static double retry;
        double now = now_s();
        if (now < retry) return;
        retry = now + 10;
        if (foot_mix_hook()) return;
    }
    if (!wr(g_foot_mix_data, &state, sizeof state)) g_foot_mix_state = state;
}

void game_foot_mix_restore(void) {
    if (!g_foot_mix_data) return;
    game_foot_mix(0, 0);
    uint8_t cur[8];
    if (!code_rw(FOOT_MIX_CALL, cur, sizeof cur, 0) && !memcmp(cur, g_foot_mix_call, sizeof cur) &&
        !code_rw(FOOT_MIX_CALL, (void *)foot_mix_orig, sizeof cur, 1)) L("foot mix: guard out");
}

// ---- the on-foot station wheel without headphones ----
// The engine's action builder 0x637E6D0 adds the on-foot radio actions (0x585C293B wheel: hold d-pad left
// INPUT_PLAYER_MENU; 0x07C46049 on/off; 0xE6C15332 next station) only when the local ped's component 7 holds
// HeadphoneType = standard (0x6381060 / 0x638109D). The 36-byte guard after the component lookup starts with a jmp to
// a cave (phoned's code space) with the same checks plus our flag (data space): flag set -> straight to the three adds
// (0x63810A7); flag 0 -> the original exits and the native lookup with the same rax/edx (0x638108A), else on after
// the guard. rax, rdx and the flags are as the original leaves them; rcx is saved below the red zone.
// Notes: scratch/wheel-gate-re.md. Older builds rewrote the 36 bytes in place (WG_OLD: their flag at a fixed place).
#define WG_SITE      0x6380FFEull
#define WG_FLAG      data_ptr(0x7C)    // u8, the first byte after the mailbox's power entry
#define WG_ADDS      0x63810A7ull
#define WG_NATIVE    0x638108Aull
#define WG_CAVE      cave_at(3, "fruitymusic.wgate", 0x50, WG_SITE)
static const uint8_t WG_ORIG[36] = {
    0x48, 0x85, 0xC0, 0x0F, 0x84, 0xEC, 0x00, 0x00, 0x00,            // test rax, rax; je 0x63810F3
    0x83, 0xB8, 0x54, 0x01, 0x00, 0x00, 0x00, 0x0F, 0x84, 0xDF, 0x00, 0x00, 0x00,   // cmp [rax+0x154], 0; je
    0x8B, 0x90, 0xD0, 0x02, 0x00, 0x00, 0x85, 0xD2, 0x0F, 0x84, 0xD1, 0x00, 0x00, 0x00 };  // edx = [rax+0x2D0]; je
static const uint8_t WG_OLD[36] = {
    0x80, 0x3D, 0xB7, 0x5E, 0x84, 0x08, 0x00,                        // cmp byte [0xEBC6EBC], 0
    0x0F, 0x85, 0x9C, 0x00, 0x00, 0x00,                              // jne 0x63810A7 (the three adds)
    0x31, 0xD2, 0x48, 0x85, 0xC0, 0x74, 0x78,                        // xor edx, edx; test rax, rax; je 0x638108A
    0x39, 0x90, 0x54, 0x01, 0x00, 0x00, 0x74, 0x70,                  // cmp [rax+0x154], edx; je 0x638108A
    0x0B, 0x90, 0xD0, 0x02, 0x00, 0x00, 0x74, 0x68 };                // or edx, [rax+0x2D0]; je 0x638108A
static unsigned wg_code(uint8_t *c, uint64_t cave, uint64_t flag) {
    unsigned n = 0;
#define B(...) do { const uint8_t t_[] = { __VA_ARGS__ }; memcpy(c + n, t_, sizeof t_); n += sizeof t_; } while (0)
#define REL(to) do { int32_t r_ = (int32_t)((int64_t)(to) - (int64_t)(cave + n + 4)); memcpy(c + n, &r_, 4); n += 4; } while (0)
    B(0x48, 0x8D, 0x64, 0x24, 0x80);                     // lea rsp, [rsp - 0x80] (past the red zone; no flags)
    B(0x51, 0x48, 0xB9); memcpy(c + n, &flag, 8); n += 8; // push rcx; mov rcx, imm64 flag
    B(0x80, 0x39, 0x00, 0x59);                           // cmp byte [rcx], 0; pop rcx
    B(0x48, 0x8D, 0xA4, 0x24, 0x80, 0x00, 0x00, 0x00);   // lea rsp, [rsp + 0x80]
    B(0x0F, 0x85); REL(WG_ADDS);                         // jne adds
    B(0x31, 0xD2, 0x48, 0x85, 0xC0, 0x0F, 0x84); REL(WG_NATIVE);           // xor edx, edx; test rax, rax; je native
    B(0x39, 0x90, 0x54, 0x01, 0x00, 0x00, 0x0F, 0x84); REL(WG_NATIVE);     // cmp [rax+0x154], edx; je native
    B(0x0B, 0x90, 0xD0, 0x02, 0x00, 0x00, 0x0F, 0x84); REL(WG_NATIVE);     // or edx, [rax+0x2D0]; je native
    B(0xE9); REL(WG_SITE + 36);                          // on after the guard
#undef B
#undef REL
    return n;
}
static int g_wg_in;
static uint8_t g_wg_jmp[5];
static int wheel_gate(int on) {               // 0 ok; the jmp stays in (with the flag 0 the cave is the original)
    uint8_t f = on ? 1 : 0;
    if (!on) { if (g_wg_in) { wr(WG_FLAG, &f, 1); L("foot wheel: off"); } return 0; }
    if (!g_wg_in) {
        uint64_t cave = WG_CAVE, flag = WG_FLAG;
        if (!cave || !flag) { L("foot wheel: no code / data space"); return -1; }
        uint8_t code[0x50], have[0x50], cur[36];
        unsigned n = wg_code(code, cave, flag);
        int32_t r = (int32_t)(cave - (WG_SITE + 5)); g_wg_jmp[0] = 0xE9; memcpy(g_wg_jmp + 1, &r, 4);
        if (code_rw(WG_SITE, cur, sizeof cur, 0) || code_rw(cave, have, sizeof have, 0)) { L("foot wheel: site / cave unreadable"); return -1; }
        int orig = !memcmp(cur, WG_ORIG, sizeof cur), old = !memcmp(cur, WG_OLD, sizeof cur),
            ours = !memcmp(cur, g_wg_jmp, 5) && (!memcmp(cur + 5, WG_ORIG + 5, 31) || !memcmp(cur + 5, WG_OLD + 5, 31));
        if (!orig && !old && !ours) { L("foot wheel: unexpected bytes at %llx: not changed", (unsigned long long)WG_SITE); return -1; }
        if (memcmp(have, code, n)) {
            if (!blk_free(have, sizeof have)) { L("foot wheel: cave block holds something else"); return -1; }
            if (code_rw(cave, code, n, 1) || code_rw(cave, have, n, 0) || memcmp(have, code, n)) { L("foot wheel: cave write failed"); return -1; }
        }
        if (wr(flag, &f, 1)) return -1;
        if (!ours && (code_rw(WG_SITE, g_wg_jmp, 5, 1) || code_rw(WG_SITE, cur, 5, 0) || memcmp(cur, g_wg_jmp, 5))) { L("foot wheel: site write failed"); return -1; }
        L("foot wheel: guard in (%llx -> cave %llx%s)", (unsigned long long)WG_SITE, (unsigned long long)cave, old ? ", an older build's guard replaced" : "");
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
    if (!code_rw(WG_SITE, cur, sizeof cur, 0) && !memcmp(cur, g_wg_jmp, 5)) {
        if (!memcmp(cur + 5, WG_ORIG + 5, 31)) code_rw(WG_SITE, (void *)WG_ORIG, 5, 1);   // the jmp out: the original again
        else code_rw(WG_SITE, (void *)WG_ORIG, sizeof WG_ORIG, 1);                         // (after an older build's guard)
    }
    g_wg_in = 0;
    L("foot wheel: guard out");
}

// ---- a script native through FruitBasket's script-thread hook (phoned's nt.asm NCREQ block) ----
// Diagnostic for pedswap: handler fn(ctx) runs on the game's script thread; 0 ok (ret filled), < 0 failed.
// The block's address is in phoned/ctl ("ctl <hex> <layout>", FruitBasket's proto.h FB_CTL_FILE). FruitBasket 0.2.3 moved
// it: 0.2.2 and older had it at 0xE7C2000, which is the game's own memory (FruitBasket issue #8), and write no
// phoned/ctl - so without it, no native calls at all.
static uint64_t g_ctl;
static uint64_t game_ctl(void) {
    if (g_ctl) return g_ctl;
    FILE *f = fopen("/data/fruitbasket/phoned/ctl", "r"); if (!f) return 0;
    unsigned long long a = 0; if (fscanf(f, "ctl %llx", &a) != 1) a = 0; fclose(f);
    return g_ctl = a;
}
#define NC_REQ   (game_ctl() + 0xe40)
#define NC_ARGC  (game_ctl() + 0xe44)
#define NC_FN    (game_ctl() + 0xe48)
#define NC_RET   (game_ctl() + 0xe50)
#define NC_ARGS  (game_ctl() + 0x650)
int game_native(uint64_t fn, int argc, const uint64_t *args, uint64_t ret[3]) {
    if (argc < 0 || argc > 16 || !fn) return -1;
    if (!game_ctl()) { static int said; if (!said++) L("native calls: off (no phoned/ctl: FruitBasket 0.2.3 or newer is needed)"); return -5; }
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

// ---- getting in / out: the radio you get to plays the station the one you left played ----
// veh = 1: the vehicle's radio (on, tuned to st); 0: the on-foot radio (through the helper). 0 ok, < 0 not done.
int game_follow(uint64_t st, int veh) {
    if (!st || !g_radio) return -1;
    uint64_t E = veh ? veh_emitter(0) : ped_emitter();
    if (!E) return -2;
    if (!veh) { int r = foot_request(E, st, 1); if (r == 0) wheel_gate(1); return r < 0 ? -3 : 0; }
    if (r64(E) != EM_VEH_VT) return -4;
    uint32_t v = 1;
    int ro = req_top(E, EM_ON_LIST, &v, 4, 0x14, 4), rs = req_top(E, EM_ST_LIST, &st, 8, 0x18, 4);
    return ro < 0 || rs < 0 ? -3 : 0;
}

// On foot: a station picked on the game's own wheel (headphones) is the game's request beside ours; ours (priority 11,
// above the no-headphones off) would keep winning, so a game station request newer than ours is taken over as ours.
// 1 taken over, 0 nothing newer, < 0 not readable.
int game_foot_adopt(void) {
    uint8_t inv = 0;
    if (!g_radio || rd(g_radio + R_IN_VEH, &inv, 1) || (inv & 1)) return -1;   // (ours in the list: the helper is in)
    uint64_t E = ped_emitter(); if (!E) return -1;
    struct { uint32_t cap, count; uint64_t data; } h;
    if (rd(E + EM_ST_LIST, &h, sizeof h) || !h.data || !h.count || h.count > 8) return -1;
    struct { uint64_t st; uint32_t t, owner; int32_t prio; uint8_t a, b; uint16_t pad; } e[8];
    if (rd(h.data, e, h.count * 0x18ull)) return -1;
    int ours = -1, nw = -1;
    for (uint32_t i = 0; i < h.count; i++) if (e[i].owner == FOOT_OWNER) ours = (int)i;
    if (ours < 0) return 0;
    for (uint32_t i = 0; i < h.count; i++)
        if ((int)i != ours && e[i].st && e[i].st != e[ours].st && (int32_t)(e[i].t - e[ours].t) > 0 && (nw < 0 || (int32_t)(e[i].t - e[nw].t) > 0)) nw = (int)i;
    if (nw < 0) return 0;
    L("foot radio: the game's wheel picked %llx (owner %x): taken over", (unsigned long long)e[nw].st, e[nw].owner);
    return foot_request(E, e[nw].st, 1) == 0 ? 1 : -2;
}

// The radio you are not using, pre-tuned to the station the one you use plays, so getting in / out starts on it at once
// (no blip of the other radio's own station, no retune gap). In a vehicle: the on-foot radio gets our request (on, st)
// without waiting: it is applied on its first update (the on-foot radio is not updated in a vehicle: it is when you are
// out). On foot: the player's vehicle (the last one; R_VEH) gets its station list's top entry (its power is left alone:
// a parked car stays as it is). 1 written, 0 already there, < 0 not done.
int game_prearm(uint64_t st, int veh) {
    static uint64_t ped_E, ped_st, veh_E, veh_st; static int ped_bad;
    if (!st || !g_radio) return -1;
    if (veh) {
        uint64_t E = ped_emitter();
        if (!E || ped_bad || foot_hook()) return -2;
        if (E == ped_E && st == ped_st) return 0;
        uint32_t sa[2]; if (rd(FOOT_MB + 8, sa, 8)) return -3;
        if (sa[0] != sa[1] && E == ped_E) {   // an earlier one outstanding (the on-foot radio is not updated in a vehicle):
            struct { uint64_t st; uint32_t t, owner; int32_t prio; uint8_t a, b; uint16_t pad; } se = { st, 0xFFFFFFFFu, FOOT_OWNER, FOOT_PRIO, 0, 0, 0 };
            if (wr(FOOT_MB + 0x10, &se, 0x18)) return -3;   // its station replaced in place (not read while not updated)
            if (r32(FOOT_MB + 0xC) == sa[0]) { ped_E = 0; return -4; }   // picked up meanwhile: post anew next time
        } else {
            struct { uint64_t st; uint32_t t, owner; int32_t prio; uint8_t a, b; uint16_t pad; } se = { st, 0xFFFFFFFFu, FOOT_OWNER, FOOT_PRIO, 0, 0, 0 };
            struct { uint32_t v, t, owner; int32_t prio; uint8_t a, b; uint16_t pad; } pe = { 1u, 0xFFFFFFFFu, FOOT_OWNER, FOOT_PRIO, 0, 0, 0 };
            uint32_t seq = ++g_foot_seq;
            if (wr(FOOT_MB, &E, 8) || wr(FOOT_MB + 0x10, &se, 0x18) || wr(FOOT_MB + 0x28, &pe, 0x14) || wr(FOOT_MB + 8, &seq, 4)) { ped_bad = 1; return -3; }
        }
        ped_E = E; ped_st = st;
        L("prearm: on-foot radio -> %llx (applied when you get out)", (unsigned long long)st);
        return 1;
    }
    ped_E = 0;   // on foot: the next vehicle stint posts afresh
    uint64_t E = veh_emitter(0);
    if (!E || r64(E) != EM_VEH_VT) return -2;
    struct { uint32_t cap, count; uint64_t data; } h;
    if (rd(E + EM_ST_LIST, &h, sizeof h) || !h.data) return -3;
    uint64_t top = h.count ? r64(h.data) : 0;
    if (top == st) { veh_E = E; veh_st = st; return 0; }
    if (E == veh_E && st == veh_st) return 0;   // written once; the game put its own back: leave it (getting in follows)
    int r = req_top(E, EM_ST_LIST, &st, 8, 0x18, 4);
    veh_E = E; veh_st = st;
    L("prearm: vehicle radio %llx -> %llx (%d)", (unsigned long long)E, (unsigned long long)st, r);
    return r < 0 ? r : 1;
}

// ---- the vehicle's radio off (ours), and given back ----
// Off: the power request list's top entry (the game's own, usually the vehicle default owner 3 prio 3) set to off; its
// value before is kept to give back. With no entry: one of ours (owner -1), taken out again when given back.
// In a vehicle the game's radio-active flag (R_ON, 0x6C7FC0 -> 0x6C8BDE) latches: with the vehicle's radio not on it
// returns its own last value while robj+0x100B is set (set getting in, 0x6167FA9 / 0x616B860, and kept as long as R_VEH
// is, 0x6CCF7C), so the radio's off (E+0x3D7 0) is not heard: the station plays on. With the radio off, R_ON cleared
// once stays clear (the latch only holds a 1). Owner = (t, owner, prio) of the entries we changed.
#define CP_MAX 4
static struct { uint64_t E, data; int n, added; uint32_t id[CP_MAX][3], orig[CP_MAX]; } g_cp;
static int car_release(void) {   // our change of the vehicle's radio undone: 0 done / nothing to do, < 0 not (forgotten)
    if (!g_cp.E) return 0;
    uint64_t E = g_cp.E; int added = g_cp.added, n = g_cp.n; g_cp.E = 0;
    struct { uint32_t cap, count; uint64_t data; } h;
    if (r64(E) != EM_VEH_VT || rd(E + EM_ON_LIST, &h, sizeof h) || !h.data || h.count > 64) { L("vehicle radio: gone, nothing to give back"); return -2; }
    uint32_t e[5];
    if (added) {   // ours: on again (as it was), then out once the radio is on (count 0: the radio stays as it is)
        if (h.count != 1 || h.data != g_cp.data || rd(h.data, e, sizeof e) || memcmp(e + 1, g_cp.id[0], 12)) return 0;
        uint32_t one = 1; uint8_t on = 0;
        if (wr(h.data, &one, 4)) return -3;
        for (int i = 0; i < 40 && !on; i++) { struct timespec ts = { 0, 5000000 }; nanosleep(&ts, NULL); rd(E + EM_ON, &on, 1); }
        if (on && !rd(E + EM_ON_LIST, &h, sizeof h) && h.count == 1 && h.data == g_cp.data && !rd(h.data, e, sizeof e) &&
            !memcmp(e + 1, g_cp.id[0], 12)) { uint32_t z = 0; wr(E + EM_ON_LIST + 4, &z, 4); L("vehicle radio: given back (on, our request out)"); }
        else L("vehicle radio: given back (on; our request left in: the radio did not update)");
        return 0;
    }
    int k = 0;
    for (uint32_t i = 0; i < h.count; i++) {
        if (rd(h.data + i * 0x14ull, e, sizeof e)) return -3;
        for (int j = 0; j < n; j++)
            if (!memcmp(e + 1, g_cp.id[j], 12) && e[0] == 2 && g_cp.orig[j] != 2) { wr(h.data + i * 0x14ull, &g_cp.orig[j], 4); k++; }
    }
    L("vehicle radio: given back (%d request%s as the game had %s)", k, k == 1 ? "" : "s", k == 1 ? "it" : "them");
    return 0;
}
int game_car_power(int on) {   // 0: the player's vehicle's radio off (0 = off and silent); 1: given back to the game
    if (on) return car_release();
    uint64_t V = g_radio ? veh_emitter(0) : 0;
    if (!V || r64(V) != EM_VEH_VT) return -2;
    if (g_cp.E && g_cp.E != V) car_release();   // another vehicle's: given back first
    struct { uint32_t cap, count; uint64_t data; } h;
    if (rd(V + EM_ON_LIST, &h, sizeof h) || !h.data || h.count > 64 || h.cap > 64) return -3;
    uint32_t e[5], off = 2;
    if (h.count) {
        if (rd(h.data, e, sizeof e)) return -3;
        if (g_cp.E != V || g_cp.added) { memset(&g_cp, 0, sizeof g_cp); g_cp.E = V; }
        int j = 0;
        while (j < g_cp.n && memcmp(e + 1, g_cp.id[j], 12)) j++;
        if (j == g_cp.n) {   // a top entry not seen yet: kept (the oldest dropped when full)
            if (j == CP_MAX) { memmove(g_cp.id, g_cp.id + 1, sizeof g_cp.id[0] * (CP_MAX - 1)); memmove(g_cp.orig, g_cp.orig + 1, sizeof g_cp.orig[0] * (CP_MAX - 1)); j--; }
            else g_cp.n++;
            memcpy(g_cp.id[j], e + 1, 12); g_cp.orig[j] = e[0];
        }
        g_cp.data = h.data;
        if (e[0] != 2 && (wr(h.data, &off, 4) || r64(V + EM_ON_LIST + 8) != h.data)) return -3;
    } else {
        if (g_cp.E) car_release();
        if (req_top(V, EM_ON_LIST, &off, 4, 0x14, 4) < 0 || rd(V + EM_ON_LIST, &h, sizeof h) || rd(h.data, e, sizeof e)) return -3;
        memset(&g_cp, 0, sizeof g_cp); g_cp.E = V; g_cp.data = h.data; g_cp.added = 1; g_cp.n = 1; memcpy(g_cp.id[0], e + 1, 12);
    }
    for (int i = 0; i < 40; i++) {   // within a few frames: the radio off, then the latched flag cleared
        uint8_t eon = 1, ron = 1; rd(V + EM_ON, &eon, 1); rd(g_radio + R_ON, &ron, 1);
        if (!eon && !ron) { L("vehicle radio: off (E %llx)", (unsigned long long)V); return 0; }
        if (!eon) { uint8_t z = 0; wr(g_radio + R_ON, &z, 1); }
        struct timespec ts = { 0, 5000000 }; nanosleep(&ts, NULL);
    }
    uint8_t eon = 1; rd(V + EM_ON, &eon, 1);
    L("vehicle radio: not off within 200 ms (on %u)", eon);
    return -4;
}

// ---- the wheel's icons loaded without the wheel (scratch/icon-load-re.md) ----
// The game streams an icon in only while something holds it (the wheel does while open). A cave runs the request the
// game's own script native makes, 0x1BAC2F0(keys, n, 3, 8, 0), through the native-call block: args[0] = n, args[1..n]
// = keys (copied by the game before it returns), ret[0] = the request entry (0: failed). Never released: the icons
// stay in for the session (~2 MB). Once per run: re-requesting would leak entries.
#define ICONREQ_CAVE cave_at(4, "fruitymusic.iconreq", 0x30, 0)   // (phoned's code space; absolute call: any address)
static const uint8_t ICONREQ_CODE[47] = {   // push rbx; rbx = ctx; rax = [ctx] (args); esi = n; rdi = keys; edx 3; ecx 8; r8d 0;
    0x53, 0x48, 0x89, 0xFB, 0x48, 0x8B, 0x07, 0x8B, 0x30, 0x48, 0x8D, 0x78, 0x08,   // call 0x1BAC2F0; [[ctx+8]] = rax; pop; ret
    0xBA, 0x03, 0x00, 0x00, 0x00, 0xB9, 0x08, 0x00, 0x00, 0x00, 0x45, 0x31, 0xC0,
    0x48, 0xB8, 0xF0, 0xC2, 0xBA, 0x01, 0x00, 0x00, 0x00, 0x00, 0xFF, 0xD0,
    0x48, 0x8B, 0x4B, 0x08, 0x48, 0x89, 0x01, 0x5B, 0xC3 };
static int g_iconreq_done; static uint64_t g_iconreq_entry[2];
static int iconreq_cave(void) {
    uint8_t have[sizeof ICONREQ_CODE]; uint64_t cave = ICONREQ_CAVE;
    if (!cave || code_rw(cave, have, sizeof have, 0)) return -1;
    if (!memcmp(have, ICONREQ_CODE, sizeof have)) return 0;
    if (!blk_free(have, sizeof have)) { L("icons: cave block holds something else"); return -1; }
    if (code_rw(cave, (void *)ICONREQ_CODE, sizeof ICONREQ_CODE, 1) || code_rw(cave, have, sizeof have, 0) ||
        memcmp(have, ICONREQ_CODE, sizeof have)) { L("icons: cave write failed"); return -1; }
    return 0;
}
void game_icon_stat(void) {   // diagnostics: each wheel row's icon (key, slot, texture, pixels) and our requests
    uint64_t rows = g_radio ? r64(g_radio + R_UI_ROWS) : 0; uint16_t c = g_radio ? r16(g_radio + R_UI_COUNT) : 0;
    int in = 0;
    for (uint16_t i = 0; rows && i < c && i < 64; i++) {
        uint64_t k = r64(rows + i * 0x18ull + 8), o = icon_obj(k), t = icon_texture(k);
        uint16_t sl = o ? r16(o + 6) : 0; if (t && r64(t + 0x18)) in++;
        L("icons: row %2u %08x key %016llx obj %llx slot %u tex %llx px %llx", i, r32(rows + i * 0x18ull), (unsigned long long)k,
          (unsigned long long)o, sl, (unsigned long long)t, (unsigned long long)(t ? r64(t + 0x18) : 0));
    }
    for (int j = 0; j < 2; j++) if (g_iconreq_entry[j])
        L("icons: request %d entry %llx: +0 %016llx ready %u", j, (unsigned long long)g_iconreq_entry[j],
          (unsigned long long)r64(g_iconreq_entry[j]), (unsigned)(r32(g_iconreq_entry[j] + 0xC) >> 8) & 1);
    L("icons: %d of %u in", in, c);
}
int game_icon_load(void) {   // request every wheel row's icon, once per run: 0 done (or already), < 0 not done
    if (g_iconreq_done) return 0;
    if (strchr(g_skip, 'L')) return -1;
    uint64_t rows = g_radio ? r64(g_radio + R_UI_ROWS) : 0; uint16_t c = g_radio ? r16(g_radio + R_UI_COUNT) : 0;
    if (!rows || !c || c > 64) return -1;
    uint64_t keys[64]; int n = 0, out = 0;
    for (uint16_t i = 0; i < c; i++) {
        uint64_t k = r64(rows + i * 0x18ull + 8); uint8_t f = 0; uint64_t t = icon_texture_f(k, &f);
        if (!(t && r64(t + 0x18))) out++;
        if (k && icon_obj(k)) keys[n++] = k;   // (known to the catalog)
    }
    if (!out) { g_iconreq_done = 1; L("icons: all %u in already (an earlier request holds them)", c); return 0; }
    if (!n || iconreq_cave()) return -1;
    g_iconreq_done = 1;   // (from here on never again this run, whatever happens: no request loops)
    for (int b = 0, j = 0; b < n && j < 2; b += 15, j++) {
        uint64_t a[16], ret[3] = {0}; int m = n - b < 15 ? n - b : 15;
        a[0] = (uint64_t)m; memcpy(a + 1, keys + b, 8ull * m);
        int r = game_native(ICONREQ_CAVE, m + 1, a, ret);
        g_iconreq_entry[j] = r ? 0 : ret[0];
        L("icons: requested %d icons (%d..%d): %s, entry %llx", m, b, b + m - 1, r ? "native call failed" : ret[0] ? "ok" : "refused",
          (unsigned long long)g_iconreq_entry[j]);
        if (r || !ret[0]) return -2;
    }
    return 0;
}
