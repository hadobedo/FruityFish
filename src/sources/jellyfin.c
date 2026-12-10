// jellyfin.c - the Jellyfin source: the library and the audio from a Jellyfin server (src/jellyfin/ is the client).
// The server transcodes every track to 48 kHz stereo WAV, so nothing is decoded on the console.
// Copyright (C) 2026 hadobedo. GPL-3.0-or-later (see LICENSE).
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "source.h"
#include "../config.h"
#include "../jellyfin/jf.h"
#include "../jellyfin/jf_pcm.h"
#include "../net/net.h"

struct jf_ctx { src_add_fn add; void *ud; };
static int jf_cb(const jf_item *it, void *ud) {
    struct jf_ctx *c = ud;
    src_item s = { it->id, it->album_id, it->name[0] ? it->name : it->id, it->artist, it->album, it->track_no, it->secs };
    return c->add(&s, c->ud);
}
static int jf_load(src_log_fn log, const char *login, src_add_fn add, void *ud, int max) {
    struct jf_ctx c = { add, ud };
    int n = jf_load_library(CFG_JELLYFIN, log, login, jf_cb, &c, max);
    if (n >= 0 && log) log("jellyfin: %d tracks", n);
    return n;
}
static void *jf_open(const char *key, int start_s, char *why, int wn) { return jf_pcm_open(key, 48000, start_s, why, wn); }
static long jf_read(void *h, int16_t *out, long frames) { return jf_pcm_read(h, out, frames); }
static void jf_info(void *h, char *out, int n) {
    int rate = 0, ch = 0; jf_pcm_format(h, &rate, &ch);
    snprintf(out, (size_t)n, "wav %d Hz %d ch from the server", rate, ch);
}
static void jf_close(void *h) { jf_pcm_close(h); }
static uint8_t *jf_image(const char *id, size_t *len) {
    char u[1024]; uint8_t *b = NULL;
    jf_image_url(id, 256, u, sizeof u);
    if (net_get(u, jf_headers(), &b, len, 4 << 20, NULL) == 0 && *len > 0) return b;
    free(b);
    return NULL;
}
static uint8_t *jf_cover(const char *key, const char *album_key, size_t *len) {
    uint8_t *b = jf_image(key, len);
    if (!b && album_key && album_key[0]) b = jf_image(album_key, len);
    return b;
}

const source src_jellyfin = { "jellyfin", "Jellyfin", jf_load, jf_status, jf_open, jf_read, jf_info, jf_close, jf_cover, NULL };
