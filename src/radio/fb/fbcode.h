// fbcode.h - code (and data) space in the game for a payload's own hooks, from FruitBasket's phone host (phoned 0.2+).
//
// The game's code padding (the end of the eboot's .text) is shared by many mods (VI-Patch, frame generation, ...) that
// each pick fixed places in it, so two of them can pick the same bytes. Ask phoned instead: it hands out blocks from
// the free end of another game module's code, keeps a ledger per game process and never gives the same bytes twice.
//
//   int st; uint64_t at = fb_code_alloc("myapp.hook", 120, site, &st);   // 0: no block (st: PH_CODE_*, proto.h)
//
// - The same tag in the same game process gets the same address back (a restarted payload finds its code there).
// - A new block holds ud2 (0f 0b) until you write it: before writing, accept ud2 or your own bytes, nothing else.
// - near: a rel32 hook site (call/jmp cave from there); 0 when the block is reached through absolute pointers.
// - Code must run at any address: rel32 to game code is fixed up when writing (target - (insn_end)), or absolute.
// - Execute-only memory: never read data from the block (it faults); data goes in the game's writable memory.
// Header-only: copy fbcode.h + proto.h into a payload; the FruitBasket SDK's apps have phone_code_alloc (phone.h).
#pragma once
#include <stdint.h>
#include <string.h>
#include <unistd.h>
#include <sys/time.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include "proto.h"

static inline uint64_t fb_space_alloc_(int type, const char *tag, uint32_t len, uint64_t near, int *status) {
    int st = PH_CODE_NOHOST; uint64_t at = 0;
    int s = socket(AF_INET, SOCK_DGRAM, 0);
    if (s < 0) { if (status) *status = st; return 0; }
    struct sockaddr_in me, host; memset(&me, 0, sizeof me); me.sin_family = AF_INET; me.sin_addr.s_addr = htonl(0x7f000001);
    memset(&host, 0, sizeof host); host.sin_family = AF_INET; host.sin_port = htons(PH_PORT); host.sin_addr.s_addr = htonl(0x7f000001);
    struct timeval tv; gettimeofday(&tv, 0);
    struct ph_code q; memset(&q, 0, sizeof q);
    q.h.type = (uint8_t)type; q.h.ver = PH_VER; q.h.len = sizeof q; q.h.token = (uint32_t)(tv.tv_usec ^ tv.tv_sec * 1000003u ^ (uint32_t)getpid() << 16);
    strncpy(q.h.slug, "fbcode", sizeof q.h.slug - 1); strncpy(q.tag, tag, sizeof q.tag - 1); q.len = len; q.near = near;
    if (!bind(s, (struct sockaddr *)&me, sizeof me))
        for (int tries = 0; tries < 4 && st == PH_CODE_NOHOST; tries++) {   // (UDP: asked again; the answer is the same)
            sendto(s, &q, sizeof q, 0, (struct sockaddr *)&host, sizeof host);
            for (;;) {
                fd_set rs; FD_ZERO(&rs); FD_SET(s, &rs); struct timeval w = {type == PH_DATA ? 1 : 0, 300000};   // (data: the first one waits for the game)
                if (select(s + 1, &rs, 0, 0, &w) <= 0) break;
                union { struct ph_hdr h; struct ph_codeack a; } m;
                ssize_t n = recv(s, &m, sizeof m, 0);
                if (n < (ssize_t)sizeof m.h || m.h.token != q.h.token) continue;
                if (m.h.type == PH_RESET) { st = PH_CODE_OLDHOST; break; }   // a phoned without code space (0.1)
                if (m.h.type == PH_CODEACK && n >= (ssize_t)sizeof m.a && !strncmp(m.a.tag, q.tag, sizeof q.tag)) {
                    st = m.a.status; at = st == PH_CODE_OK ? m.a.addr : 0; break; }
            }
        }
    close(s); if (status) *status = st; return at;
}
static inline uint64_t fb_code_alloc(const char *tag, uint32_t len, uint64_t near, int *status) { return fb_space_alloc_(PH_CODE, tag, len, near, status); }
// Data space: len bytes of writable game memory (16-aligned; zeroed when new) for a payload's caves, out of a block of
// the game's own heap (phoned asks the game once per run: needs its always-on hook, "nc" in phoned/version). Same tag,
// same address for the game's run. Never fixed places in the game's .bss: other mods keep their state there.
static inline uint64_t fb_data_alloc(const char *tag, uint32_t len, int *status) { return fb_space_alloc_(PH_DATA, tag, len, 0, status); }
static inline const char *fb_code_err(int st) {
    switch (st) {
    case PH_CODE_OK: return "ok"; case PH_CODE_NOGAME: return "the game isn't running"; case PH_CODE_NOPOOL: return "no space (another game build, or for data: phoned's always-on hook isn't running)";
    case PH_CODE_FULL: return "no room left"; case PH_CODE_FAR: return "out of rel32 reach of the hook site"; case PH_CODE_BAD: return "bad request";
    case PH_CODE_OLDHOST: return "phoned is older than FruitBasket 0.2"; default: return "phoned not running"; }
}
