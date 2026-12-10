// decode.c - audio files to 48 kHz stereo int16: dr_mp3 / dr_flac / dr_wav / stb_vorbis (third_party/, public
// domain or MIT-0) decode to float, then the first two channels (mono: both) are resampled to 48 kHz (4-point
// Hermite) and clipped to int16.
// Copyright (C) 2026 hadobedo. GPL-3.0-or-later (see LICENSE).
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "decode.h"

#define DR_MP3_IMPLEMENTATION
#include "../third_party/dr_mp3.h"
#define DR_FLAC_IMPLEMENTATION
#include "../third_party/dr_flac.h"
#define DR_WAV_IMPLEMENTATION
#include "../third_party/dr_wav.h"
#define STB_VORBIS_NO_PUSHDATA_API
#include "../third_party/stb_vorbis.c"

#define OUT_RATE 48000
#define BLK 4096                      // frames decoded at a time

struct dec {
    int kind;
    unsigned rate, ch;
    drmp3 mp3;
    drflac *flac;
    drwav wav;
    stb_vorbis *ogg;
    float *tmp;                       // BLK frames as decoded (ch channels)
    float b[(BLK + 8) * 2];           // stereo input: 1 frame of history, then the decoded block
    int n, eof;                       // frames in b; the file has ended (3 frames of silence appended)
    double ph, step;                  // the output position in b's frames; input frames per output frame
};

int dec_kind(const char *name) {
    const char *e = strrchr(name, '.');
    if (!e) return DEC_NONE;
    if (!strcasecmp(e, ".mp3")) return DEC_MP3;
    if (!strcasecmp(e, ".flac")) return DEC_FLAC;
    if (!strcasecmp(e, ".wav")) return DEC_WAV;
    if (!strcasecmp(e, ".ogg") || !strcasecmp(e, ".oga")) return DEC_OGG;
    return DEC_NONE;
}
static const char *kind_name(int k) {
    return k == DEC_MP3 ? "mp3" : k == DEC_FLAC ? "flac" : k == DEC_WAV ? "wav" : k == DEC_OGG ? "ogg" : "?";
}

static long native(dec *d, float *o, long n) {
    switch (d->kind) {
    case DEC_MP3:  return (long)drmp3_read_pcm_frames_f32(&d->mp3, (drmp3_uint64)n, o);
    case DEC_FLAC: return (long)drflac_read_pcm_frames_f32(d->flac, (drflac_uint64)n, o);
    case DEC_WAV:  return (long)drwav_read_pcm_frames_f32(&d->wav, (drwav_uint64)n, o);
    case DEC_OGG:  return stb_vorbis_get_samples_float_interleaved(d->ogg, (int)d->ch, o, (int)(n * d->ch));
    }
    return 0;
}
// Drop what the resampler no longer needs, then decode the next block. 0: nothing more.
static int refill(dec *d) {
    int from = (int)d->ph - 1;
    if (from < 0) from = 0;
    if (from > d->n) from = d->n;
    memmove(d->b, d->b + from * 2, (size_t)(d->n - from) * 2 * sizeof(float));
    d->n -= from;
    d->ph -= from;
    if (d->eof) return 0;
    long got = native(d, d->tmp, BLK);
    if (got <= 0) {   // the end: silence to interpolate the last frames against
        memset(d->b + d->n * 2, 0, 3 * 2 * sizeof(float));
        d->n += 3;
        d->eof = 1;
        return 1;
    }
    float *o = d->b + d->n * 2;
    for (long i = 0; i < got; i++) {
        const float *s = d->tmp + i * d->ch;
        o[i * 2] = s[0];
        o[i * 2 + 1] = d->ch > 1 ? s[1] : s[0];
    }
    d->n += (int)got;
    return 1;
}

long dec_read(dec *d, int16_t *out, long frames) {
    long i = 0;
    while (i < frames) {
        int k = (int)d->ph;
        if (k + 2 >= d->n) { if (!refill(d)) break; continue; }
        float t = (float)(d->ph - k);
        for (int c = 0; c < 2; c++) {
            float y0 = d->b[(k - 1) * 2 + c], y1 = d->b[k * 2 + c], y2 = d->b[(k + 1) * 2 + c], y3 = d->b[(k + 2) * 2 + c];
            float c1 = 0.5f * (y2 - y0), c2 = y0 - 2.5f * y1 + 2.0f * y2 - 0.5f * y3, c3 = 0.5f * (y3 - y0) + 1.5f * (y1 - y2);
            float v = ((c3 * t + c2) * t + c1) * t + y1;
            v *= 32767.0f;
            out[i * 2 + c] = (int16_t)(v > 32767.0f ? 32767 : v < -32768.0f ? -32768 : (int)v);
        }
        d->ph += d->step;
        i++;
    }
    return i;
}

dec *dec_open(const char *path, int start_s, char *why, int wn) {
    int kind = dec_kind(path);
    if (kind == DEC_NONE) { snprintf(why, (size_t)wn, "not an audio file"); return NULL; }
    dec *d = calloc(1, sizeof *d);
    if (!d) { snprintf(why, (size_t)wn, "out of memory"); return NULL; }
    d->kind = kind;
    int ok = 0;
    switch (kind) {
    case DEC_MP3:
        if ((ok = drmp3_init_file(&d->mp3, path, NULL))) { d->rate = d->mp3.sampleRate; d->ch = d->mp3.channels; }
        break;
    case DEC_FLAC:
        if ((ok = (d->flac = drflac_open_file(path, NULL)) != NULL)) { d->rate = d->flac->sampleRate; d->ch = d->flac->channels; }
        break;
    case DEC_WAV:
        if ((ok = drwav_init_file(&d->wav, path, NULL))) { d->rate = d->wav.sampleRate; d->ch = d->wav.channels; }
        break;
    case DEC_OGG: {
        int err = 0;
        if ((ok = (d->ogg = stb_vorbis_open_filename(path, &err, NULL)) != NULL)) {
            stb_vorbis_info vi = stb_vorbis_get_info(d->ogg);
            d->rate = vi.sample_rate; d->ch = (unsigned)vi.channels;
        }
        break;
    }
    }
    if (!ok) { snprintf(why, (size_t)wn, "cannot read it as %s", kind_name(kind)); free(d); return NULL; }
    if (!d->rate || !d->ch || d->ch > 8 || d->rate > 384000 || !(d->tmp = malloc((size_t)BLK * d->ch * sizeof(float)))) {
        snprintf(why, (size_t)wn, "unsupported %s: %u Hz, %u channels", kind_name(kind), d->rate, d->ch);
        d->tmp = NULL;
        dec_close(d);
        return NULL;
    }
    if (start_s > 0) {
        unsigned long long f = (unsigned long long)start_s * d->rate;
        switch (kind) {
        case DEC_MP3:  drmp3_seek_to_pcm_frame(&d->mp3, f); break;
        case DEC_FLAC: drflac_seek_to_pcm_frame(d->flac, f); break;
        case DEC_WAV:  drwav_seek_to_pcm_frame(&d->wav, f); break;
        case DEC_OGG:  stb_vorbis_seek(d->ogg, (unsigned)f); break;
        }
    }
    d->step = (double)d->rate / OUT_RATE;
    d->n = 1;      // one frame of silent history
    d->ph = 1;
    return d;
}

void dec_info(dec *d, char *out, int n) { snprintf(out, (size_t)n, "%s %u Hz %u ch", kind_name(d->kind), d->rate, d->ch); }

void dec_close(dec *d) {
    if (!d) return;
    switch (d->kind) {
    case DEC_MP3:  if (d->rate) drmp3_uninit(&d->mp3); break;
    case DEC_FLAC: if (d->flac) drflac_close(d->flac); break;
    case DEC_WAV:  if (d->rate) drwav_uninit(&d->wav); break;
    case DEC_OGG:  if (d->ogg) stb_vorbis_close(d->ogg); break;
    }
    free(d->tmp);
    free(d);
}

int dec_wav_secs(const char *path) {
    drwav w;
    if (!drwav_init_file(&w, path, NULL)) return 0;
    int s = w.sampleRate ? (int)(w.totalPCMFrameCount / w.sampleRate) : 0;
    drwav_uninit(&w);
    return s;
}
