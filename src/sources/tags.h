// tags.h - what a music file says about itself: ID3v2/ID3v1 (MP3), Vorbis comments (FLAC, Ogg), embedded pictures.
// Copyright (C) 2026 hadobedo. GPL-3.0-or-later (see LICENSE).
#pragma once
#include <stddef.h>
#include <stdint.h>

typedef struct { char title[256], artist[256], album[256]; int track_no, secs; } tag_info;   // "" / 0 = not found

void     tags_read(const char *path, tag_info *t);           // only reads the headers, never the audio
uint8_t *tags_picture(const char *path, size_t *len);        // the embedded cover (JPEG / PNG bytes), NULL if none
