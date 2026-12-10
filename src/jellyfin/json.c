// json.c - just enough JSON for Jellyfin's item lists (from GTA6-FM-jellyfin's jellyfin.c, same author).
// Copyright (C) 2026 hadobedo. GPL-3.0-or-later (see LICENSE).
#include <stdlib.h>
#include <string.h>
#include "json.h"

static const char *ws(const char *p) {
    while (*p == ' ' || *p == '\n' || *p == '\r' || *p == '\t') p++;
    return p;
}
static int hexv(char h) {
    if (h >= '0' && h <= '9') return h - '0';
    if (h >= 'a' && h <= 'f') return h - 'a' + 10;
    if (h >= 'A' && h <= 'F') return h - 'A' + 10;
    return -1;
}
static size_t put_utf8(char *out, size_t o, size_t n, unsigned v) {
    if (!out) return o;
    if (v < 0x80) { if (o + 1 < n) out[o++] = (char)v; }
    else if (v < 0x800) { if (o + 2 < n) { out[o++] = (char)(0xC0 | v >> 6); out[o++] = (char)(0x80 | (v & 0x3F)); } }
    else if (v < 0x10000) { if (o + 3 < n) { out[o++] = (char)(0xE0 | v >> 12); out[o++] = (char)(0x80 | ((v >> 6) & 0x3F)); out[o++] = (char)(0x80 | (v & 0x3F)); } }
    else if (o + 4 < n) { out[o++] = (char)(0xF0 | v >> 18); out[o++] = (char)(0x80 | ((v >> 12) & 0x3F));
                          out[o++] = (char)(0x80 | ((v >> 6) & 0x3F)); out[o++] = (char)(0x80 | (v & 0x3F)); }
    return o;
}
static const char *u4(const char *p, unsigned *v) {
    *v = 0;
    for (int i = 0; i < 4; i++) { int h = hexv(p[i]); if (h < 0) return NULL; *v = *v << 4 | (unsigned)h; }
    return p + 4;
}

const char *json_str(const char *p, char *out, size_t n) {
    if (*p != '"') return NULL;
    p++;
    size_t o = 0;
    while (*p && *p != '"') {
        unsigned c = (unsigned char)*p++;
        if (c == '\\') {
            char e = *p++;
            if (!e) return NULL;
            if (e == 'u') {
                unsigned v;
                if (!(p = u4(p, &v))) return NULL;
                if (v >= 0xD800 && v < 0xDC00 && p[0] == '\\' && p[1] == 'u') {   // surrogate pair
                    unsigned lo; const char *q = u4(p + 2, &lo);
                    if (q && lo >= 0xDC00 && lo < 0xE000) { v = 0x10000 + ((v - 0xD800) << 10) + (lo - 0xDC00); p = q; }
                    else v = '?';
                } else if (v >= 0xD800 && v < 0xE000) v = '?';
                o = put_utf8(out, o, n, v);
                continue;
            }
            c = (e == 'n' || e == 'r' || e == 't' || e == 'b' || e == 'f') ? ' ' : (unsigned char)e;
        }
        if (out && o + 1 < n) out[o++] = (char)c;
    }
    if (*p != '"') return NULL;
    if (out && n) out[o] = 0;
    return p + 1;
}

const char *json_skip(const char *p) {
    p = ws(p);
    if (*p == '"') return json_str(p, NULL, 0);
    if (*p == '{' || *p == '[') {
        int depth = 0;
        while (*p) {
            if (*p == '"') { if (!(p = json_str(p, NULL, 0))) return NULL; continue; }
            if (*p == '{' || *p == '[') depth++;
            else if ((*p == '}' || *p == ']') && --depth == 0) return p + 1;
            p++;
        }
        return NULL;
    }
    while (*p && *p != ',' && *p != '}' && *p != ']') p++;   // number, true, false, null
    return p;
}

const char *json_field(const char *p, const char *name) {
    p = ws(p);
    if (*p++ != '{') return NULL;
    for (;;) {
        char key[64];
        p = json_str(ws(p), key, sizeof key);
        if (!p || *(p = ws(p)) != ':') return NULL;
        p = ws(p + 1);
        if (!strcmp(key, name)) return p;
        p = json_skip(p);
        if (!p || *(p = ws(p)) != ',') return NULL;
        p++;
    }
}

int json_items(const char *json, int bare, int (*cb)(const jf_item *, void *), void *ud) {
    const char *p = ws(json);
    if (!bare) {
        if (!(p = strstr(json, "\"Items\""))) return -1;
        p = ws(p + 7);
        if (*p != ':') return -1;
        p = ws(p + 1);
    }
    if (*p != '[') return -1;
    p++;
    int count = 0;
    for (;;) {
        p = ws(p);
        if (!*p || *p == ']') break;
        if (*p == ',') { p++; continue; }
        if (*p != '{') { if (!(p = json_skip(p))) break; continue; }
        p++;
        jf_item it;
        char first_artist[160] = "";
        memset(&it, 0, sizeof it);
        for (;;) {
            p = ws(p);
            if (*p == '}') { p++; break; }
            if (*p == ',') { p++; continue; }
            char k[32];
            if (!(p = json_str(p, k, sizeof k))) return count;
            p = ws(p);
            if (*p != ':') return count;
            const char *v = ws(p + 1);
            if (*v == '"' && !strcmp(k, "Id")) p = json_str(v, it.id, sizeof it.id);
            else if (*v == '"' && !strcmp(k, "AlbumId")) p = json_str(v, it.album_id, sizeof it.album_id);
            else if (*v == '"' && !strcmp(k, "Name")) p = json_str(v, it.name, sizeof it.name);
            else if (*v == '"' && !strcmp(k, "AlbumArtist")) p = json_str(v, it.artist, sizeof it.artist);
            else if (*v == '"' && !strcmp(k, "Album")) p = json_str(v, it.album, sizeof it.album);
            else if (*v >= '0' && *v <= '9' && !strcmp(k, "IndexNumber")) { it.track_no = atoi(v); p = json_skip(v); }
            else if (*v >= '0' && *v <= '9' && !strcmp(k, "RunTimeTicks")) { it.secs = (int)(strtoll(v, NULL, 10) / 10000000); p = json_skip(v); }
            else if (*v == '[' && !strcmp(k, "Artists")) {
                const char *a = ws(v + 1);
                if (*a == '"') json_str(a, first_artist, sizeof first_artist);
                p = json_skip(v);
            } else p = json_skip(v);
            if (!p) return count;
        }
        if (!it.artist[0]) memcpy(it.artist, first_artist, sizeof it.artist);
        count++;
        if (it.id[0] && cb && cb(&it, ud)) break;
    }
    return count;
}

const char *json_next(const char **it) {
    const char *p = ws(*it);
    if (*p == '[' || *p == ',') p = ws(p + 1);
    if (!*p || *p == ']') return NULL;
    const char *e = p;
    if (!(*it = json_skip(e))) *it = "";
    return e;
}
const char *json_path(const char *p, const char *a, const char *b) {
    if (p && a) p = json_field(p, a);
    if (p && b) p = json_field(p, b);
    return p;
}
long long json_num(const char *p) {   // a number, or a number in a string ("123")
    if (!p) return 0;
    p = ws(p);
    if (*p == '"') p++;
    return strtoll(p, NULL, 10);
}
const char *json_get(const char *obj, const char *name, char *out, size_t n) {   // a string member into out ("" if none)
    const char *v = obj ? json_field(obj, name) : NULL;
    if (n) out[0] = 0;
    if (v && *(v = ws(v)) == '"') json_str(v, out, n);
    return out;
}
