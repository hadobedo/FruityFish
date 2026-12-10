// source.h - where the music comes from. Each source (Jellyfin, Plex, local files) lists its tracks and opens one as
// 48 kHz interleaved stereo int16, the format the game's radio ring holds; the player knows nothing else about it.
// Copyright (C) 2026 hadobedo. GPL-3.0-or-later (see LICENSE).
#pragma once
#include <stddef.h>
#include <stdint.h>

typedef void (*src_log_fn)(const char *fmt, ...);

// One track as a source reports it. The strings are the source's (copied by the player during the callback).
typedef struct {
    const char *key;        // the source's own id: a Jellyfin item id, a file path, a Plex ratingKey
    const char *album_key;  // for the album's cover, "" if none
    const char *title, *artist, *album;   // "" if unknown (title: never empty, the file name at worst)
    int track_no;           // 0 = unknown
    int secs;               // 0 = unknown
} src_item;

typedef int (*src_add_fn)(const src_item *it, void *ud);   // nonzero: stop listing

typedef struct source {
    const char *id;         // "jellyfin", "plex", "local": radio.txt sources=, the control protocol
    const char *name;       // "Jellyfin" (shown in the phone app)
    // Lists the tracks (up to max). login: this source's sign-in fields ("url\tuser\tpass"), NULL = the saved settings.
    // Returns the count, -1 if not set up or failed (status() says why).
    int (*load)(src_log_fn log, const char *login, src_add_fn add, void *ud, int max);
    const char *(*status)(void);   // "ok <who>", "error <reason>", "off <reason>"
    // A track as audio from start_s seconds in. NULL and a reason in why on failure.
    void *(*open)(const char *key, int start_s, char *why, int wn);
    long (*read)(void *h, int16_t *out, long frames);   // 48 kHz stereo frames; 0 = the end, < 0 = an error
    void (*info)(void *h, char *out, int n);            // what it decodes, for the log ("flac 44100 Hz 2 ch")
    void (*close)(void *h);
    // The track's picture, else its album's, as JPEG / PNG bytes (malloc'd; NULL = none). Runs in the cover thread.
    uint8_t *(*cover)(const char *key, const char *album_key, size_t *len);
    // Optional (NULL): the source's own commands, "srcctl <id> <cmd>" on the control port (Plex: "pin", "poll").
    // The reply goes in out; returns nonzero when the library should be loaded again.
    int (*ctl)(const char *cmd, char *out, int n);
} source;

extern const source src_jellyfin, src_local, src_plex;
extern const source *const g_sources[];   // every source, NULL-terminated
const source *src_by_id(const char *id, size_t n);   // n: the id's length (ids are matched in comma lists)
