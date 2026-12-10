// jf_pcm.h - a track as PCM, transcoded by the Jellyfin server (no decoder on the console).
// Copyright (C) 2026 hadobedo. GPL-3.0-or-later (see LICENSE).
#pragma once
#include <stdint.h>

typedef struct jf_pcm jf_pcm;
// Opens item id as 16-bit WAV. On failure returns NULL and a reason in why.
jf_pcm *jf_pcm_open(const char *id, int rate, int start_s, char *why, int wn);   // start_s: seconds in
// Up to `frames` interleaved stereo int16 frames at `rate` (whatever the server sent: resampled / upmixed here).
// > 0 frames, 0 at the end of the track, < 0 on a network error.
long jf_pcm_read(jf_pcm *p, int16_t *out, long frames);
void jf_pcm_format(jf_pcm *p, int *rate, int *channels);   // what the server actually sent
void jf_pcm_close(jf_pcm *p);
