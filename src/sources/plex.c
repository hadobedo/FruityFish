// plex.c - the Plex source: the music sections of a Plex Media Server, the original files played directly (MP3,
// FLAC, WAV, Ogg; decoded here through httpio). Other formats (AAC, ALAC) are left out for now: Plex transcodes
// music only to HLS.
// Sign-in: "srcctl plex pin" asks plex.tv for a code for plex.tv/link, "srcctl plex poll" waits for it, then
// picks the first server that answers (local addresses first) and saves plex.txt. Or by hand: url= and token=.
// Copyright (C) 2026 hadobedo. GPL-3.0-or-later (see LICENSE).
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <unistd.h>

#include "source.h"
#include "decode.h"
#include "httpio.h"
#include "../config.h"
#include "../net/net.h"
#include "../jellyfin/json.h"

#define CFG_PLEX  DATA_DIR "/plex.txt"   // url=, token=, client=, server=, section=, limit=
#define PLEX_TV   "https://plex.tv/api/v2"
#define PAGE      1000

static struct { char url[256], token[160], client[40], server[96], section[96]; int limit; } g_c;
static char g_status[160] = "not set up";
static long long g_pin;
static char g_hdr[512];

static void cfg_load(void) {
    memset(&g_c, 0, sizeof g_c);
    FILE *f = fopen(CFG_PLEX, "r");
    if (!f) return;
    char l[512];
    while (fgets(l, sizeof l, f)) {
        l[strcspn(l, "\r\n")] = 0;
        char *v = strchr(l, '=');
        if (l[0] == '#' || !v) continue;
        *v++ = 0;
        if (!strcmp(l, "url")) snprintf(g_c.url, sizeof g_c.url, "%s", v);
        else if (!strcmp(l, "token")) snprintf(g_c.token, sizeof g_c.token, "%s", v);
        else if (!strcmp(l, "client")) snprintf(g_c.client, sizeof g_c.client, "%s", v);
        else if (!strcmp(l, "server")) snprintf(g_c.server, sizeof g_c.server, "%s", v);
        else if (!strcmp(l, "section")) snprintf(g_c.section, sizeof g_c.section, "%s", v);
        else if (!strcmp(l, "limit")) g_c.limit = atoi(v);
    }
    fclose(f);
    size_t n = strlen(g_c.url);
    while (n && g_c.url[n - 1] == '/') g_c.url[--n] = 0;
}
static void cfg_save(void) {
    FILE *f = fopen(CFG_PLEX, "w");
    if (!f) return;
    fprintf(f, "# " APP_NAME " Plex settings (the phone app signs in through plex.tv/link).\n"
               "# section: one music library by name or number (empty: all); limit: most tracks (0: all)\n"
               "url=%s\ntoken=%s\nclient=%s\nserver=%s\nsection=%s\nlimit=%d\n",
            g_c.url, g_c.token, g_c.client, g_c.server, g_c.section, g_c.limit);
    fclose(f);
}
static void ensure_client(void) {   // this console's id for plex.tv (its device list), made once
    if (g_c.client[0]) return;
    srand((unsigned)time(NULL) ^ (unsigned)getpid() ^ (unsigned)(uintptr_t)&g_c);
    for (int i = 0; i < 32; i++) g_c.client[i] = "0123456789abcdef"[rand() & 15];
    g_c.client[32] = 0;
    cfg_save();
}
static const char *headers(const char *token) {
    snprintf(g_hdr, sizeof g_hdr, "Accept: application/json\r\nX-Plex-Product: " APP_NAME "\r\nX-Plex-Version: " APP_VERSION
             "\r\nX-Plex-Platform: PlayStation 5\r\nX-Plex-Device-Name: " APP_NAME " on PS5\r\nX-Plex-Client-Identifier: %s\r\n%s%s%s",
             g_c.client, token && token[0] ? "X-Plex-Token: " : "", token && token[0] ? token : "", token && token[0] ? "\r\n" : "");
    return g_hdr;
}
static void urlenc(const char *in, char *out, size_t n) {
    size_t o = 0;
    for (; *in && o + 4 < n; in++) {
        unsigned char c = (unsigned char)*in;
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' || c == '~') out[o++] = (char)c;
        else o += (size_t)snprintf(out + o, n - o, "%%%02X", c);
    }
    out[o] = 0;
}
static char *get(const char *url, const char *token, size_t max, int *err) {   // a JSON body, NUL-terminated
    uint8_t *b = NULL; size_t n = 0;
    int r = net_get(url, headers(token), &b, &n, max, NULL);
    if (err) *err = r;
    if (r) { free(b); return NULL; }
    return (char *)b;
}

// ---- the library
struct pt { char *key, *album_key, *title, *artist, *album; int no, secs; };
static int pt_cmp(const void *a, const void *b) {
    const struct pt *x = a, *y = b;
    int c = strcasecmp(x->artist, y->artist);
    if (!c) c = strcasecmp(x->album, y->album);
    if (!c) c = x->no - y->no;
    if (!c) c = strcasecmp(x->title, y->title);
    return c;
}
static int kind_of(const char *container) {
    char n[16];
    snprintf(n, sizeof n, "x.%s", container);
    return dec_kind(n);
}
// One page of a section's tracks into *v. Returns the tracks in the page (playable or not), -1 on error.
static int page(const char *sec, int start, struct pt **v, int *nv, int *cap, int max, int *skipped) {
    char u[512];
    snprintf(u, sizeof u, "%s/library/sections/%s/all?type=10&X-Plex-Container-Start=%d&X-Plex-Container-Size=%d", g_c.url, sec, start, PAGE);
    int err = 0;
    char *j = get(u, g_c.token, 32u << 20, &err);
    if (!j) { snprintf(g_status, sizeof g_status, "track list failed (%d %s)", err, err < 0 ? net_why : ""); return -1; }
    const char *it = json_path(j, "MediaContainer", "Metadata"), *m;
    int seen = 0;
    if (it) while ((m = json_next(&it))) {
        seen++;
        if (*nv >= max) continue;
        const char *media = json_field(m, "Media"), *m0, *parts, *p0;
        if (!media || !(m0 = json_next(&media)) || !(parts = json_field(m0, "Part")) || !(p0 = json_next(&parts))) continue;
        char cont[16], pkey[320], title[256], artist[256], oartist[256], album[256], thumb[200];
        json_get(p0, "container", cont, sizeof cont);
        if (!cont[0]) json_get(m0, "container", cont, sizeof cont);
        json_get(p0, "key", pkey, sizeof pkey);
        int kind = kind_of(cont);
        if (kind == DEC_NONE || !pkey[0]) { (*skipped)++; continue; }
        json_get(m, "title", title, sizeof title);
        json_get(m, "grandparentTitle", artist, sizeof artist);
        json_get(m, "originalTitle", oartist, sizeof oartist);   // the track's own artist on a compilation
        json_get(m, "parentTitle", album, sizeof album);
        json_get(m, "parentThumb", thumb, sizeof thumb);
        if (!thumb[0]) json_get(m, "thumb", thumb, sizeof thumb);
        if (*nv == *cap) {
            int c = *cap ? *cap * 2 : 1024;
            struct pt *nn = realloc(*v, (size_t)c * sizeof *nn);
            if (!nn) break;
            *v = nn; *cap = c;
        }
        char key[340];
        snprintf(key, sizeof key, "%s:%s", cont, pkey);   // "flac:/library/parts/123/456/file.flac"
        struct pt *t = &(*v)[(*nv)++];
        t->key = strdup(key); t->album_key = strdup(thumb); t->title = strdup(title[0] ? title : pkey);
        t->artist = strdup(oartist[0] ? oartist : artist); t->album = strdup(album);
        t->no = (int)json_num(json_field(m, "index"));
        t->secs = (int)(json_num(json_field(m, "duration")) / 1000);
        if (!t->key || !t->album_key || !t->title || !t->artist || !t->album) { (*nv)--; break; }
    }
    free(j);
    return seen;
}

static int p_load(src_log_fn log, const char *login, src_add_fn add, void *ud, int max) {
    cfg_load();
    ensure_client();
    if (login && *login) {   // "<url>\t<token>"
        const char *tab = strchr(login, '\t');
        if (!tab) { snprintf(g_status, sizeof g_status, "sign-in: expected a server address and a token"); return -1; }
        snprintf(g_c.url, sizeof g_c.url, "%.*s", (int)(tab - login), login);
        snprintf(g_c.token, sizeof g_c.token, "%s", tab + 1);
        size_t n = strlen(g_c.url);
        while (n && g_c.url[n - 1] == '/') g_c.url[--n] = 0;
        g_c.server[0] = 0;
        cfg_save();
    }
    if (!g_c.url[0] || !g_c.token[0]) { snprintf(g_status, sizeof g_status, "not set up"); return -1; }
    if (g_c.limit > 0 && g_c.limit < max) max = g_c.limit;

    char u[512];
    int err = 0;
    snprintf(u, sizeof u, "%s/library/sections", g_c.url);
    char *j = get(u, g_c.token, 1u << 20, &err);
    if (!j) {
        snprintf(g_status, sizeof g_status, err == 401 ? "the token was refused: sign in again" : "server %s not reached (%d %s)",
                 g_c.server[0] ? g_c.server : g_c.url, err, err < 0 ? net_why : "");
        if (log) log("plex: %s", g_status);
        return -1;
    }
    struct pt *v = NULL;
    int nv = 0, cap = 0, skipped = 0, nsec = 0;
    const char *it = json_path(j, "MediaContainer", "Directory"), *d;
    if (it) while ((d = json_next(&it))) {
        char type[16], key[32], title[96];
        json_get(d, "type", type, sizeof type);
        json_get(d, "key", key, sizeof key);
        json_get(d, "title", title, sizeof title);
        if (strcmp(type, "artist") || !key[0]) continue;   // (music sections are type "artist")
        if (g_c.section[0] && strcmp(g_c.section, key) && strcasecmp(g_c.section, title)) continue;
        nsec++;
        for (int start = 0, k; (k = page(key, start, &v, &nv, &cap, max, &skipped)) > 0 && nv < max; start += k)
            if (k < PAGE) break;
    }
    free(j);
    qsort(v, (size_t)nv, sizeof *v, pt_cmp);
    int n = 0, stop = 0;
    for (int i = 0; i < nv; i++) {
        src_item s = { v[i].key, v[i].album_key, v[i].title, v[i].artist, v[i].album, v[i].no, v[i].secs };
        if (!stop && !(stop = add(&s, ud))) n++;
        free(v[i].key); free(v[i].album_key); free(v[i].title); free(v[i].artist); free(v[i].album);
    }
    free(v);
    if (!nsec) snprintf(g_status, sizeof g_status, "%s: no music library", g_c.server[0] ? g_c.server : g_c.url);
    else snprintf(g_status, sizeof g_status, "%s: %d tracks%s", g_c.server[0] ? g_c.server : "server", n,
                  skipped ? " (AAC / ALAC files left out)" : "");
    if (log) log("plex: %s, %d sections, %d left out (format)", g_status, nsec, skipped);
    return nsec ? n : -1;
}
static const char *p_status(void) { return g_status; }

static void *p_open(const char *key, int start_s, char *why, int wn) {
    const char *colon = strchr(key, ':');
    if (!colon) { snprintf(why, (size_t)wn, "bad track key"); return NULL; }
    char cont[16], u[700];
    snprintf(cont, sizeof cont, "%.*s", (int)(colon - key), key);
    snprintf(u, sizeof u, "%s%s", g_c.url, colon + 1);
    dec_io io;
    if (http_io(u, headers(g_c.token), &io, why, wn)) return NULL;
    return dec_open_io(io, kind_of(cont), start_s, why, wn);
}
static long p_read(void *h, int16_t *out, long frames) { return dec_read(h, out, frames); }
static void p_info(void *h, char *out, int n) {
    char d[64]; dec_info(h, d, sizeof d);
    snprintf(out, (size_t)n, "%s from Plex", d);
}
static void p_close(void *h) { dec_close(h); }
static uint8_t *p_cover(const char *key, const char *album_key, size_t *len) {
    if (!album_key || !album_key[0] || !g_c.url[0]) return NULL;
    char e[600], u[900];
    urlenc(album_key, e, sizeof e);
    snprintf(u, sizeof u, "%s/photo/:/transcode?width=256&height=256&minSize=1&upscale=1&url=%s", g_c.url, e);
    char hdr[512];
    snprintf(hdr, sizeof hdr, "X-Plex-Token: %s\r\nX-Plex-Client-Identifier: %s\r\n", g_c.token, g_c.client);   // (this runs in the cover thread: not g_hdr)
    uint8_t *b = NULL;
    if (net_get(u, hdr, &b, len, 4u << 20, NULL) == 0 && *len > 0) return b;
    free(b);
    return NULL;
}

// ---- sign-in through plex.tv/link
static int try_server(const char *url, const char *token) {
    char u[300];
    snprintf(u, sizeof u, "%s/identity", url);
    char *j = get(u, token, 64 * 1024, NULL);
    free(j);
    return j != NULL;
}
static int find_server(const char *user_token, char *out, int n) {
    char *j = get(PLEX_TV "/resources?includeHttps=1&includeRelay=0", user_token, 4u << 20, NULL);
    if (!j) { snprintf(out, (size_t)n, "err could not list your servers (%s)", net_why); return 0; }
    for (int pass = 0; pass < 2; pass++) {   // local addresses, then the others
        const char *it = j, *r;
        while ((r = json_next(&it))) {
            char provides[64], name[96], tok[160];
            json_get(r, "provides", provides, sizeof provides);
            if (!strstr(provides, "server")) continue;
            json_get(r, "name", name, sizeof name);
            json_get(r, "accessToken", tok, sizeof tok);
            const char *cit = json_field(r, "connections"), *c;
            if (cit) while ((c = json_next(&cit))) {
                const char *loc = json_field(c, "local");
                int local = loc && !strncmp(loc, "true", 4);
                if (local != !pass) continue;
                char addr[64], uri[200], cand[200];
                json_get(c, "address", addr, sizeof addr);
                json_get(c, "uri", uri, sizeof uri);
                long long port = json_num(json_field(c, "port"));
                const char *try_[2] = { NULL, uri };
                if (local && addr[0] && port) { snprintf(cand, sizeof cand, "http://%s:%lld", addr, port); try_[0] = cand; }
                for (int k = 0; k < 2; k++) {
                    if (!try_[k] || !try_[k][0] || !try_server(try_[k], tok[0] ? tok : user_token)) continue;
                    snprintf(g_c.url, sizeof g_c.url, "%s", try_[k]);
                    snprintf(g_c.token, sizeof g_c.token, "%s", tok[0] ? tok : user_token);
                    snprintf(g_c.server, sizeof g_c.server, "%s", name);
                    cfg_save();
                    snprintf(out, (size_t)n, "ok %s", name);
                    free(j);
                    return 1;
                }
            }
        }
    }
    free(j);
    snprintf(out, (size_t)n, "err no Plex server answered");
    return 0;
}
static int p_ctl(const char *cmd, char *out, int n) {
    cfg_load();
    ensure_client();
    if (!strcmp(cmd, "pin")) {   // -> "code ABCD": enter it at plex.tv/link
        uint8_t *b = NULL;
        int r = net_post(PLEX_TV "/pins?strong=false", headers(NULL), "", &b, 64 * 1024);
        char code[16] = "";
        if (!r && b) { g_pin = json_num(json_field((char *)b, "id")); json_get((char *)b, "code", code, sizeof code); }
        free(b);
        if (r || !g_pin || !code[0]) { snprintf(out, (size_t)n, "err plex.tv: %d %s", r, r < 0 ? net_why : ""); return 0; }
        snprintf(out, (size_t)n, "code %s", code);
        return 0;
    }
    if (!strcmp(cmd, "poll")) {  // -> "wait", "ok <server>" (then the library loads again) or "err ..."
        if (!g_pin) { snprintf(out, (size_t)n, "err no code asked for"); return 0; }
        char u[128], tok[160];
        snprintf(u, sizeof u, PLEX_TV "/pins/%lld", g_pin);
        int err = 0;
        char *j = get(u, NULL, 64 * 1024, &err);
        if (!j) { snprintf(out, (size_t)n, err == 404 ? "err the code expired" : "err plex.tv: %d", err); if (err == 404) g_pin = 0; return 0; }
        json_get(j, "authToken", tok, sizeof tok);
        free(j);
        if (!tok[0]) { snprintf(out, (size_t)n, "wait"); return 0; }
        g_pin = 0;
        return find_server(tok, out, n);
    }
    if (!strcmp(cmd, "forget")) { g_c.url[0] = g_c.token[0] = g_c.server[0] = 0; cfg_save(); snprintf(out, (size_t)n, "ok"); snprintf(g_status, sizeof g_status, "not set up"); return 1; }
    snprintf(out, (size_t)n, "err commands: pin, poll, forget");
    return 0;
}

const source src_plex = { "plex", "Plex", p_load, p_status, p_open, p_read, p_info, p_close, p_cover, p_ctl };
