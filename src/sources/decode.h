// decode.h - audio files (MP3, FLAC, WAV, Ogg Vorbis) to 48 kHz stereo int16, the radio ring's format.
// Copyright (C) 2026 hadobedo. GPL-3.0-or-later (see LICENSE).
#pragma once
#include <stddef.h>
#include <stdint.h>

enum { DEC_NONE, DEC_MP3, DEC_FLAC, DEC_WAV, DEC_OGG };
int dec_kind(const char *name);   // by the extension; DEC_NONE: not an audio file we play

// Where the bytes come from (a file, an HTTP stream). seek: whence 0 set / 1 current / 2 end, 0 = done.
typedef struct dec_io {
    void *u;
    size_t (*read)(void *u, void *buf, size_t n);
    int (*seek)(void *u, long long off, int whence);
    long long (*tell)(void *u);
    void (*close)(void *u);
} dec_io;

typedef struct dec dec;
dec *dec_open(const char *path, int start_s, char *why, int wn);   // NULL: why says
dec *dec_open_io(dec_io io, int kind, int start_s, char *why, int wn);   // io is closed with the dec (or on failure)
long dec_read(dec *d, int16_t *out, long frames);                   // stereo frames at 48 kHz; 0 = the end
void dec_info(dec *d, char *out, int n);                            // "flac 44100 Hz 2 ch"
void dec_close(dec *d);
int  dec_wav_secs(const char *path);                                // WAV length (no tags to read it from), 0 = unknown
