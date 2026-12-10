// json.h - just enough JSON for Jellyfin's item lists.
// Copyright (C) 2026 hadobedo. GPL-3.0-or-later (see LICENSE).
#pragma once
#include <stddef.h>
#include "jf.h"

// Parses a JSON string at p (at the opening quote) into out (UTF-8, up to n-1 bytes, out may be NULL).
// Returns the pointer after the closing quote, or NULL.
const char *json_str(const char *p, char *out, size_t n);
// Finds a direct member of an object. Returns its value's start, or NULL.
const char *json_field(const char *p, const char *name);
// Walks the objects of {"Items": [...]} (bare = 0) or of a top-level array (bare = 1), calling cb with
// Id / AlbumId / Name / AlbumArtist (else Artists[0]) / RunTimeTicks filled in. cb returns nonzero to stop.
// Returns the number of objects seen, -1 if there is no such array.
int json_items(const char *json, int bare, int (*cb)(const jf_item *, void *), void *ud);
