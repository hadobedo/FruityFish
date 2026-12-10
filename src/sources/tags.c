// tags.c - tags and embedded cover art from MP3 (ID3v2.2-2.4, ID3v1), FLAC (metadata blocks) and Ogg Vorbis
// (comments, through stb_vorbis). Seeks past what it does not need, so listing a library reads a few KB per file.
// Copyright (C) 2026 hadobedo. GPL-3.0-or-later (see LICENSE).
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "tags.h"
#include "decode.h"
#define STB_VORBIS_HEADER_ONLY
#define STB_VORBIS_NO_PUSHDATA_API
#include "../third_party/stb_vorbis.c"

#define PIC_MAX (8u << 20)   // bigger embedded pictures are skipped
#define TXT_MAX 2048

static uint32_t be32(const uint8_t *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }
static uint32_t le32(const uint8_t *p) { return (uint32_t)p[3] << 24 | (uint32_t)p[2] << 16 | (uint32_t)p[1] << 8 | p[0]; }
static uint32_t syncsafe(const uint8_t *p) { return (uint32_t)(p[0] & 0x7f) << 21 | (uint32_t)(p[1] & 0x7f) << 14 | (uint32_t)(p[2] & 0x7f) << 7 | (p[3] & 0x7f); }

static void put_utf8(char **o, char *end, uint32_t c) {
    char b[4]; int n;
    if (c < 0x80) { b[0] = (char)c; n = 1; }
    else if (c < 0x800) { b[0] = (char)(0xc0 | c >> 6); b[1] = (char)(0x80 | (c & 0x3f)); n = 2; }
    else if (c < 0x10000) { b[0] = (char)(0xe0 | c >> 12); b[1] = (char)(0x80 | (c >> 6 & 0x3f)); b[2] = (char)(0x80 | (c & 0x3f)); n = 3; }
    else { b[0] = (char)(0xf0 | c >> 18); b[1] = (char)(0x80 | (c >> 12 & 0x3f)); b[2] = (char)(0x80 | (c >> 6 & 0x3f)); b[3] = (char)(0x80 | (c & 0x3f)); n = 4; }
    if (*o + n >= end) return;
    memcpy(*o, b, (size_t)n);
    *o += n;
}
// An ID3 text value (encoding byte first) as UTF-8; the first string of a list.
static void id3_text(const uint8_t *d, size_t n, char *out, size_t on) {
    char *o = out, *end = out + on;
    if (!n || !on) { if (on) out[0] = 0; return; }
    int enc = d[0];
    const uint8_t *p = d + 1, *e = d + n;
    if (enc == 1 || enc == 2) {   // UTF-16 (with a BOM) / UTF-16BE
        int be = enc == 2;
        if (enc == 1 && e - p >= 2) {
            if (p[0] == 0xfe && p[1] == 0xff) { be = 1; p += 2; }
            else if (p[0] == 0xff && p[1] == 0xfe) { be = 0; p += 2; }
        }
        while (e - p >= 2) {
            uint32_t c = be ? (uint32_t)p[0] << 8 | p[1] : (uint32_t)p[1] << 8 | p[0];
            p += 2;
            if (!c) break;
            if (c >= 0xd800 && c < 0xdc00 && e - p >= 2) {
                uint32_t c2 = be ? (uint32_t)p[0] << 8 | p[1] : (uint32_t)p[1] << 8 | p[0];
                if (c2 >= 0xdc00 && c2 < 0xe000) { c = 0x10000 + ((c - 0xd800) << 10) + (c2 - 0xdc00); p += 2; }
            }
            put_utf8(&o, end, c);
        }
    } else if (enc == 3) {        // UTF-8
        while (p < e && *p && o + 1 < end) *o++ = (char)*p++;
    } else {                      // ISO-8859-1
        while (p < e && *p) put_utf8(&o, end, *p++);
    }
    *o = 0;
    while (o > out && o[-1] == ' ') *--o = 0;
}
static int lead_int(const char *s) { return atoi(s); }   // "3/12" -> 3

// "KEY=value" (Vorbis comment) into t
static void vorbis_kv(const char *s, size_t n, tag_info *t, int *have_artist) {
    const char *eq = memchr(s, '=', n);
    if (!eq) return;
    size_t kl = (size_t)(eq - s), vl = n - kl - 1;
    char v[256];
    if (vl >= sizeof v) vl = sizeof v - 1;
    memcpy(v, eq + 1, vl); v[vl] = 0;
    if (kl == 5 && !strncasecmp(s, "TITLE", 5) && !t->title[0]) snprintf(t->title, sizeof t->title, "%s", v);
    else if (kl == 6 && !strncasecmp(s, "ARTIST", 6) && !*have_artist) { snprintf(t->artist, sizeof t->artist, "%s", v); *have_artist = 1; }
    else if (kl == 11 && !strncasecmp(s, "ALBUMARTIST", 11) && !t->artist[0]) snprintf(t->artist, sizeof t->artist, "%s", v);
    else if (kl == 5 && !strncasecmp(s, "ALBUM", 5) && !t->album[0]) snprintf(t->album, sizeof t->album, "%s", v);
    else if (kl == 11 && !strncasecmp(s, "TRACKNUMBER", 11) && !t->track_no) t->track_no = lead_int(v);
}

static uint8_t *read_at(FILE *f, long at, size_t n) {
    uint8_t *b = malloc(n ? n : 1);
    if (!b) return NULL;
    if (fseek(f, at, SEEK_SET) || fread(b, 1, n, f) != n) { free(b); return NULL; }
    return b;
}

// ---- ID3v2: text frames into t (if t), the first picture into *pic (if pic). Returns the tag's length, 0 = none.
static long id3v2(FILE *f, tag_info *t, uint8_t **pic, size_t *plen) {
    uint8_t h[10];
    if (fseek(f, 0, SEEK_SET) || fread(h, 1, 10, f) != 10 || memcmp(h, "ID3", 3) || h[3] < 2 || h[3] > 4) return 0;
    int ver = h[3];
    long end = 10 + (long)syncsafe(h + 6), pos = 10;
    if ((h[5] & 0x40) && ver >= 3) {   // extended header
        uint8_t x[4];
        if (fread(x, 1, 4, f) != 4) return end;
        pos += ver == 4 ? (long)syncsafe(x) : 4 + (long)be32(x);
    }
    int hl = ver == 2 ? 6 : 10;
    while (pos + hl <= end) {
        uint8_t fh[10];
        if (fseek(f, pos, SEEK_SET) || fread(fh, 1, (size_t)hl, f) != (size_t)hl || !fh[0]) break;
        uint32_t sz = ver == 2 ? (uint32_t)fh[3] << 16 | (uint32_t)fh[4] << 8 | fh[5] : ver == 4 ? syncsafe(fh + 4) : be32(fh + 4);
        long data = pos + hl;
        pos = data + (long)sz;
        if (!sz || pos > end) break;
        if (ver >= 3 && (fh[9] & (ver == 4 ? 0x0c : 0xc0))) continue;   // compressed / encrypted
        if (ver == 4 && (fh[9] & 0x01)) { data += 4; sz -= sz >= 4 ? 4 : sz; }   // data length indicator
        char id[5] = { (char)fh[0], (char)fh[1], (char)fh[2], ver == 2 ? 0 : (char)fh[3], 0 };
        if (t) {
            char *dst = NULL; size_t dn = 0; int what = 0;
            if (!strcmp(id, "TIT2") || !strcmp(id, "TT2")) { dst = t->title; dn = sizeof t->title; }
            else if (!strcmp(id, "TPE1") || !strcmp(id, "TP1")) { dst = t->artist; dn = sizeof t->artist; }
            else if (!strcmp(id, "TPE2") || !strcmp(id, "TP2")) { if (!t->artist[0]) { dst = t->artist; dn = sizeof t->artist; } }
            else if (!strcmp(id, "TALB") || !strcmp(id, "TAL")) { dst = t->album; dn = sizeof t->album; }
            else if (!strcmp(id, "TRCK") || !strcmp(id, "TRK")) what = 1;
            else if (!strcmp(id, "TLEN") || !strcmp(id, "TLE")) what = 2;
            if (dst || what) {
                size_t n = sz < TXT_MAX ? sz : TXT_MAX;
                uint8_t *b = read_at(f, data, n);
                if (b) {
                    char v[256];
                    id3_text(b, n, dst ? dst : v, dst ? dn : sizeof v);
                    if (what == 1) t->track_no = lead_int(v);
                    if (what == 2 && atoi(v) > 0) t->secs = atoi(v) / 1000;
                    free(b);
                }
            }
        }
        if (pic && !*pic && (!strcmp(id, "APIC") || !strcmp(id, "PIC")) && sz > 8 && sz <= PIC_MAX) {
            uint8_t *b = read_at(f, data, sz);
            if (!b) continue;
            int enc = b[0];
            size_t i = 1;
            if (ver == 2) i += 3;                                   // "JPG" / "PNG"
            else { while (i < sz && b[i]) i++; i++; }               // MIME type
            i++;                                                    // picture type
            if (enc == 1 || enc == 2) { while (i + 1 < sz && (b[i] || b[i + 1])) i += 2; i += 2; }
            else { while (i < sz && b[i]) i++; i++; }               // description
            if (i < sz) {
                memmove(b, b + i, sz - i);
                *pic = b; *plen = sz - i;
            } else free(b);
        }
    }
    return end;
}
static void id3v1(FILE *f, tag_info *t) {
    uint8_t b[128];
    if (fseek(f, -128, SEEK_END) || fread(b, 1, 128, f) != 128 || memcmp(b, "TAG", 3)) return;
    struct { int off; char *dst; size_t n; } fl[] = { { 3, t->title, sizeof t->title }, { 33, t->artist, sizeof t->artist }, { 63, t->album, sizeof t->album } };
    for (int k = 0; k < 3; k++) {
        if (fl[k].dst[0]) continue;
        uint8_t v[31] = { 0 };   // ISO-8859-1 with the encoding byte id3_text wants
        memcpy(v + 1, b + fl[k].off, 30);
        id3_text(v, 31, fl[k].dst, fl[k].n);
    }
    if (!t->track_no && !b[125] && b[126]) t->track_no = b[126];
}

// ---- FLAC metadata blocks (after an ID3v2 tag, if any)
static void flac_meta(FILE *f, long at, tag_info *t, uint8_t **pic, size_t *plen) {
    uint8_t m[4];
    if (fseek(f, at, SEEK_SET) || fread(m, 1, 4, f) != 4 || memcmp(m, "fLaC", 4)) return;
    long pos = at + 4;
    int have_artist = 0;
    for (int last = 0, guard = 0; !last && guard < 64; guard++) {
        uint8_t h[4];
        if (fseek(f, pos, SEEK_SET) || fread(h, 1, 4, f) != 4) return;
        last = h[0] & 0x80;
        int type = h[0] & 0x7f;
        uint32_t len = (uint32_t)h[1] << 16 | (uint32_t)h[2] << 8 | h[3];
        long data = pos + 4;
        pos = data + (long)len;
        if (t && type == 0 && len >= 18) {   // STREAMINFO: the length
            uint8_t *b = read_at(f, data, 18);
            if (b) {
                uint32_t rate = (uint32_t)b[10] << 12 | (uint32_t)b[11] << 4 | b[12] >> 4;
                uint64_t total = (uint64_t)(b[13] & 0x0f) << 32 | be32(b + 14);
                if (rate) t->secs = (int)(total / rate);
                free(b);
            }
        } else if (t && type == 4 && len >= 8 && len <= (1u << 20)) {   // VORBIS_COMMENT
            uint8_t *b = read_at(f, data, len);
            if (!b) continue;
            uint32_t i = 4 + le32(b);
            if (i + 4 <= len) {
                uint32_t cnt = le32(b + i); i += 4;
                for (uint32_t k = 0; k < cnt && i + 4 <= len; k++) {
                    uint32_t l = le32(b + i); i += 4;
                    if (l > len - i) break;
                    vorbis_kv((const char *)b + i, l, t, &have_artist);
                    i += l;
                }
            }
            free(b);
        } else if (pic && !*pic && type == 6 && len > 32 && len <= PIC_MAX) {   // PICTURE
            uint8_t *b = read_at(f, data, len);
            if (!b) continue;
            uint32_t i = 8, l = be32(b + 4), ok = 0;                 // after the picture type: the MIME type
            do {
                if (l > len - i) break;
                i += l;
                if (len - i < 4) break;
                l = be32(b + i); i += 4;                             // the description
                if (l > len - i) break;
                i += l;
                if (len - i < 20) break;
                i += 16;                                             // width, height, depth, colours
                l = be32(b + i); i += 4;
                ok = l && l <= len - i;
            } while (0);
            if (ok) { memmove(b, b + i, l); *pic = b; *plen = l; }
            else free(b);
        }
    }
}

static void ogg_meta(const char *path, tag_info *t) {
    int err = 0;
    stb_vorbis *v = stb_vorbis_open_filename(path, &err, NULL);
    if (!v) return;
    stb_vorbis_comment c = stb_vorbis_get_comment(v);
    int have_artist = 0;
    for (int k = 0; k < c.comment_list_length; k++) vorbis_kv(c.comment_list[k], strlen(c.comment_list[k]), t, &have_artist);
    float s = stb_vorbis_stream_length_in_seconds(v);
    if (s > 0) t->secs = (int)s;
    stb_vorbis_close(v);
}

void tags_read(const char *path, tag_info *t) {
    memset(t, 0, sizeof *t);
    int kind = dec_kind(path);
    if (kind == DEC_OGG) { ogg_meta(path, t); return; }
    if (kind == DEC_WAV) { t->secs = dec_wav_secs(path); return; }
    FILE *f = fopen(path, "rb");
    if (!f) return;
    long skip = id3v2(f, t, NULL, NULL);
    if (kind == DEC_FLAC) flac_meta(f, skip, t, NULL, NULL);
    else if (kind == DEC_MP3 && (!t->title[0] || !t->artist[0])) id3v1(f, t);
    fclose(f);
}

uint8_t *tags_picture(const char *path, size_t *len) {
    int kind = dec_kind(path);
    if (kind != DEC_MP3 && kind != DEC_FLAC) return NULL;
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    uint8_t *pic = NULL;
    *len = 0;
    long skip = id3v2(f, NULL, &pic, len);
    if (!pic && kind == DEC_FLAC) flac_meta(f, skip, NULL, &pic, len);
    fclose(f);
    return pic;
}
