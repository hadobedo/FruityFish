// local.c - Local files source (not yet: lists nothing).
// Copyright (C) 2026 hadobedo. GPL-3.0-or-later (see LICENSE).
#include <stdio.h>
#include "source.h"

static int s_load(src_log_fn log, const char *login, src_add_fn add, void *ud, int max) { return -1; }
static const char *s_status(void) { return "not available yet"; }
static void *s_open(const char *key, int start_s, char *why, int wn) { snprintf(why, (size_t)wn, "not available yet"); return NULL; }
static long s_read(void *h, int16_t *out, long frames) { return -1; }
static void s_info(void *h, char *out, int n) { if (n) out[0] = 0; }
static void s_close(void *h) {}
static uint8_t *s_cover(const char *key, const char *album_key, size_t *len) { return NULL; }
const source src_local = { "local", "Local files", s_load, s_status, s_open, s_read, s_info, s_close, s_cover };
