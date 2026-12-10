// sources.c - the list of music sources.
// Copyright (C) 2026 hadobedo. GPL-3.0-or-later (see LICENSE).
#include <string.h>
#include "source.h"

const source *const g_sources[] = { &src_jellyfin, &src_plex, &src_local, NULL };

const source *src_by_id(const char *id, size_t n) {
    for (int i = 0; g_sources[i]; i++)
        if (strlen(g_sources[i]->id) == n && !strncmp(g_sources[i]->id, id, n)) return g_sources[i];
    return NULL;
}
