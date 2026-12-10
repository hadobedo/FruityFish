// jf_pcm.c - a track as PCM from the Jellyfin server (see jf_pcm.h).
// Copyright (C) 2026 hadobedo. GPL-3.0-or-later (see LICENSE).
//
// The server transcodes to WAV / pcm_s16le at the game's rate, so normally the bytes after the header go straight
// to the radio. A transcoded WAV is written to a pipe, so its RIFF / data sizes are 0 or 0xFFFFFFFF: they are
// ignored and the data runs to the end of the HTTP body. If the server sends another rate or mono anyway, it is
// converted here (linear interpolation; fine for the odd 44.1 kHz file, not hi-fi).
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "jf_pcm.h"
#include "jf.h"
#include "../net/net.h"

#define SRC_FRAMES 2048

struct jf_pcm {
    net_stream *s;
    int rate, ch, out_rate;
    uint8_t raw[SRC_FRAMES * 4 + 8]; int nraw;   // bytes not yet converted (a partial frame at most, between reads)
    int16_t src[(SRC_FRAMES + 1) * 2]; int ns;   // source frames (stereo); src[0] may be the previous block's last
    double pos, step;                             // read position in src
    int eof;
};

static uint16_t le16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }
static uint32_t le32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }

// read exactly n bytes (0 ok, -1 short / error)
static int read_full(net_stream *s, uint8_t *b, int n) {
    for (int got = 0; got < n; ) {
        long k = net_read(s, b + got, (size_t)(n - got));
        if (k <= 0) return -1;
        got += (int)k;
    }
    return 0;
}

jf_pcm *jf_pcm_open(const char *id, int rate, int start_s, char *why, int wn) {
    char url[1024];
    jf_audio_wav_url(id, rate, start_s, url, sizeof url);
    net_stream *s;
    int r = net_open(url, jf_headers(), &s);
    if (r) { snprintf(why, (size_t)wn, "HTTP %d %s", r, net_why); return NULL; }
    uint8_t h[12], ck[8], fmt[40];
    int have_fmt = 0, tag = 0, ch = 0, bits = 0; uint32_t sr = 0;
    if (read_full(s, h, 12) || memcmp(h, "RIFF", 4) || memcmp(h + 8, "WAVE", 4)) { snprintf(why, (size_t)wn, "not a WAV stream"); goto fail; }
    for (int guard = 0; guard < 32; guard++) {   // chunks up to "data"
        if (read_full(s, ck, 8)) { snprintf(why, (size_t)wn, "WAV header cut short"); goto fail; }
        uint32_t len = le32(ck + 4);
        if (!memcmp(ck, "data", 4)) break;
        if (!memcmp(ck, "fmt ", 4) && len >= 16 && len <= sizeof fmt) {
            if (read_full(s, fmt, (int)len)) goto short_hdr;
            tag = le16(fmt); ch = le16(fmt + 2); sr = le32(fmt + 4); bits = le16(fmt + 14);
            if (tag == 0xFFFE && len >= 26) tag = le16(fmt + 24);   // WAVE_FORMAT_EXTENSIBLE: the sub-format's tag
            have_fmt = 1;
            if (len & 1) { uint8_t pad; if (read_full(s, &pad, 1)) goto short_hdr; }
            continue;
        }
        if (len > 1 << 20) { snprintf(why, (size_t)wn, "WAV chunk too large"); goto fail; }
        for (uint32_t left = len + (len & 1); left; ) {             // skip LIST and friends
            uint8_t junk[256]; int k = left > sizeof junk ? (int)sizeof junk : (int)left;
            if (read_full(s, junk, k)) goto short_hdr;
            left -= (uint32_t)k;
        }
    }
    if (!have_fmt || tag != 1 || bits != 16 || (ch != 1 && ch != 2) || sr < 8000 || sr > 192000) {
        snprintf(why, (size_t)wn, "unsupported WAV (tag %d, %d bit, %d ch, %u Hz)", tag, bits, ch, sr);
        goto fail;
    }
    jf_pcm *p = calloc(1, sizeof *p);
    if (!p) { snprintf(why, (size_t)wn, "out of memory"); goto fail; }
    p->s = s; p->rate = (int)sr; p->ch = ch; p->out_rate = rate;
    p->step = (double)sr / rate;
    return p;
short_hdr:
    snprintf(why, (size_t)wn, "WAV header cut short");
fail:
    net_close(s);
    return NULL;
}

void jf_pcm_format(jf_pcm *p, int *rate, int *channels) { *rate = p->rate; *channels = p->ch; }

// more source frames into src (keeping the last one as src[0] for interpolation). 0 ok, 1 end, -1 error.
static int refill(jf_pcm *p) {
    int bpf = 2 * p->ch;
    while (p->nraw < bpf) {
        long k = net_read(p->s, p->raw + p->nraw, sizeof p->raw - (size_t)p->nraw);
        if (k == 0) return 1;
        if (k < 0) return -1;
        p->nraw += (int)k;
        if (p->nraw >= SRC_FRAMES * bpf) break;
    }
    int frames = p->nraw / bpf, keep = p->ns > 0;
    if (frames > SRC_FRAMES) frames = SRC_FRAMES;
    if (keep) { p->src[0] = p->src[2 * (p->ns - 1)]; p->src[1] = p->src[2 * (p->ns - 1) + 1]; p->pos -= p->ns - 1; }
    for (int i = 0; i < frames; i++) {
        const uint8_t *b = p->raw + i * bpf;
        int16_t l = (int16_t)le16(b), r = p->ch == 2 ? (int16_t)le16(b + 2) : l;
        p->src[2 * (i + keep)] = l; p->src[2 * (i + keep) + 1] = r;
    }
    p->ns = frames + keep;
    int used = frames * bpf;
    memmove(p->raw, p->raw + used, (size_t)(p->nraw - used));
    p->nraw -= used;
    return 0;
}

long jf_pcm_read(jf_pcm *p, int16_t *out, long frames) {
    long k = 0;
    while (k < frames) {
        int i = (int)p->pos;
        if (i + 1 >= p->ns) {                        // need src[i] and src[i + 1]
            if (p->eof) break;
            int r = refill(p);
            if (r < 0) return k ? k : -1;
            if (r > 0) { p->eof = 1; break; }
            continue;
        }
        double f = p->pos - i;
        out[2 * k]     = (int16_t)((1 - f) * p->src[2 * i]     + f * p->src[2 * i + 2]);
        out[2 * k + 1] = (int16_t)((1 - f) * p->src[2 * i + 1] + f * p->src[2 * i + 3]);
        k++;
        p->pos += p->step;
    }
    return k;
}

void jf_pcm_close(jf_pcm *p) {
    if (!p) return;
    net_close(p->s);
    free(p);
}
