// jf.h - a small client for a Jellyfin server: config, auth, users, item lists, stream and image URLs.
// Knows nothing about the game or the radio, so a later video player can use it too.
// Copyright (C) 2026 hadobedo. GPL-3.0-or-later (see LICENSE).
#pragma once
#include <stddef.h>
#include <stdint.h>

typedef void (*jf_log_fn)(const char *fmt, ...);

typedef struct {
    char id[40];          // item id (32 hex digits)
    char album_id[40];    // AlbumId, "" if none
    char name[160];       // Name
    char artist[160];     // AlbumArtist, else Artists[0]
    char album[160];      // Album, "" if none
    int  track_no;        // IndexNumber, 0 = unknown
    int  secs;            // RunTimeTicks / 10^7, 0 = unknown
} jf_item;

#define JF_URL_MAX 255
#define JF_USER_MAX 127
#define JF_PASS_MAX 511
#define JF_LOGIN_MAX (6 + JF_URL_MAX + 1 + JF_USER_MAX + 1 + JF_PASS_MAX)

// Loads the selected library with the config on disk, or signs in with login="url\tusername\tpassword".
// cb returns nonzero to stop. Returns the number of items passed to cb, -1 on error.
int jf_load_library(const char *path, jf_log_fn log, const char *login, int (*cb)(const jf_item *, void *), void *ud, int max);
const char *jf_status(void);
int jf_error(const char *reason);
void jf_wipe(void *buf, size_t n);

const char *jf_base(void);          // "http://host:8096", no trailing slash
const char *jf_headers(void);       // credentials for the URL just built on this thread; never log
// URLs carry no credentials (auth goes in jf_headers), so they are safe to log.
// PCM: 16-bit little-endian WAV, transcoded by the server to `rate` Hz and 2 channels.
void jf_audio_wav_url(const char *id, int rate, int start_s, char *out, size_t n);   // start_s: from there (s)
void jf_image_url(const char *id, int size, char *out, size_t n);
