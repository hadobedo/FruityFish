// httpio.c - see httpio.h. Reads go through one open GET; a seek back, or more than SKIP_MAX ahead, ends it and
// the next read asks for "Range: bytes=<pos>-". A server that ignores Range (200, full length) is read up to pos.
// Copyright (C) 2026 hadobedo. GPL-3.0-or-later (see LICENSE).
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "httpio.h"
#include "../net/net.h"

#define SKIP_MAX (256 * 1024)

struct hio { char *url, *hdr; net_stream *s; long long pos, len; int err; };

static long read_some(struct hio *h, void *b, size_t n) {
    size_t got = 0;
    while (got < n) {
        long k = net_read(h->s, (char *)b + got, n - got);
        if (k < 0) { h->err = 1; break; }
        if (k == 0) break;
        got += (size_t)k;
    }
    return (long)got;
}
static int open_at(struct hio *h) {
    char *hd = malloc(strlen(h->hdr) + 48);
    if (!hd) return -1;
    if (h->pos > 0) sprintf(hd, "%sRange: bytes=%lld-\r\n", h->hdr, h->pos); else strcpy(hd, h->hdr);
    int r = net_open(h->url, hd, &h->s);
    free(hd);
    if (r) { h->s = NULL; return r; }
    long long cl = net_length(h->s);
    if (h->pos > 0 && cl >= 0 && h->len >= 0 && cl == h->len) {   // Range ignored: the whole file again, skip to pos
        static char junk[16384];
        for (long long left = h->pos; left > 0; ) {
            long k = read_some(h, junk, left < (long long)sizeof junk ? (size_t)left : sizeof junk);
            if (k <= 0) { net_close(h->s); h->s = NULL; return -1; }
            left -= k;
        }
    } else if (h->len < 0 && cl >= 0) h->len = h->pos + cl;
    return 0;
}
static size_t h_read(void *u, void *b, size_t n) {
    struct hio *h = u;
    if (h->len >= 0 && h->pos >= h->len) return 0;
    if (!h->s && open_at(h)) return 0;
    long k = read_some(h, b, n);
    if (k > 0) h->pos += k;
    return k > 0 ? (size_t)k : 0;
}
static int h_seek(void *u, long long off, int whence) {
    struct hio *h = u;
    long long to = whence == 0 ? off : whence == 1 ? h->pos + off : h->len >= 0 ? h->len + off : -1;
    if (to < 0) return -1;
    if (to == h->pos) return 0;
    if (h->s && to > h->pos && to - h->pos <= SKIP_MAX) {
        static char junk[16384];
        while (h->pos < to) {
            long k = read_some(h, junk, to - h->pos < (long long)sizeof junk ? (size_t)(to - h->pos) : sizeof junk);
            if (k <= 0) break;
            h->pos += k;
        }
        if (h->pos == to) return 0;
    }
    if (h->s) { net_close(h->s); h->s = NULL; }
    h->pos = to;
    return 0;
}
static long long h_tell(void *u) { return ((struct hio *)u)->pos; }
static void h_close(void *u) {
    struct hio *h = u;
    if (h->s) net_close(h->s);
    free(h->url); free(h->hdr); free(h);
}

int http_io(const char *url, const char *headers, dec_io *io, char *why, int wn) {
    struct hio *h = calloc(1, sizeof *h);
    if (!h || !(h->url = strdup(url)) || !(h->hdr = strdup(headers ? headers : ""))) {
        if (h) { free(h->url); free(h); }
        snprintf(why, (size_t)wn, "out of memory");
        return -1;
    }
    h->len = -1;
    int r = open_at(h);
    if (r) {
        if (r > 0) snprintf(why, (size_t)wn, "HTTP %d", r); else snprintf(why, (size_t)wn, "no connection (%s)", net_why);
        h_close(h);
        return -1;
    }
    *io = (dec_io){ h, h_read, h_seek, h_tell, h_close };
    return 0;
}
