// decode.h - audio files (MP3, FLAC, WAV, Ogg Vorbis) to 48 kHz stereo int16, the radio ring's format.
// Copyright (C) 2026 hadobedo. GPL-3.0-or-later (see LICENSE).
#pragma once
#include <stdint.h>

enum { DEC_NONE, DEC_MP3, DEC_FLAC, DEC_WAV, DEC_OGG };
int dec_kind(const char *name);   // by the extension; DEC_NONE: not an audio file we play

typedef struct dec dec;
dec *dec_open(const char *path, int start_s, char *why, int wn);   // NULL: why says
long dec_read(dec *d, int16_t *out, long frames);                   // stereo frames at 48 kHz; 0 = the end
void dec_info(dec *d, char *out, int n);                            // "flac 44100 Hz 2 ch"
void dec_close(dec *d);
int  dec_wav_secs(const char *path);                                // WAV length (no tags to read it from), 0 = unknown
