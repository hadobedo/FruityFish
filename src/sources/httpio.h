// httpio.h - a file on an HTTP server as a seekable dec_io (Range requests), for decoding on the console.
// Copyright (C) 2026 hadobedo. GPL-3.0-or-later (see LICENSE).
#pragma once
#include "decode.h"

// Opens url (headers: NULL or "Name: value\r\n" lines). 0: *io is ready (dec_open_io closes it).
int http_io(const char *url, const char *headers, dec_io *io, char *why, int wn);
