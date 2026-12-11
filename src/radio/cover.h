// cover.h - album art on the radio wheel icon (The Vault's texture), fetched per track in a background thread.
// Copyright (C) 2026 hadobedo. GPL-3.0-or-later (see LICENSE).
#pragma once
int  cover_start(void (*log)(const char *fmt, ...));
struct source;
void cover_track(const struct source *src, const char *item_id, const char *album_id);   // new track: its picture, else the album's
void cover_stop(void);
void cover_bc1_to_bc7(const unsigned char *bc1, unsigned char *bc7);   // a 256x256 BC1 icon (tiled) -> BC7 (tiled)                                           // stop the thread, the game's own icon back
