// jf.c - a small client for a Jellyfin server (see jf.h).
// Copyright (C) 2026 hadobedo. GPL-3.0-or-later (see LICENSE).
//
// Config (one key=value per line, # comments on their own lines):
//   url=http://192.168.1.10:8096   the server (http or https; https is encrypted but not verified, see net.c)
//   username=<name>, password=<password>   replaced with token= after login
//   api_key=<key>                  alternative: Dashboard -> API Keys
//   user=<name>                    optional: whose library and playlists (default: the first user)
//   playlist=<name>                optional: one playlist (name search) instead of the whole library
//   parent_id=<id>                 optional: any item id (playlist, album, artist, library folder)
//   genre=<name>                   optional: only this genre
//   limit=0                        max tracks (0 = all, up to the player's maximum)
// Older keys (bitrate=, exclusive=) are accepted and ignored.
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>
#include "jf.h"
#include "json.h"
#include "../net/net.h"
#include "../config.h"

#define CLIENT_AUTH "MediaBrowser Client=\"" APP_NAME "\", Device=\"PS5\", DeviceId=\"" APP_NAME "-ps5\", Version=\"" APP_VERSION "\""
#define HEADER_SIZE 512

struct config {
    char base[JF_URL_MAX + 1], key[128], token[128], hdr[HEADER_SIZE], uid[64];
    char name[JF_USER_MAX + 1], user[128], playlist[128], parent[64], genre[128];
    int limit;
};

static jf_log_fn g_log;
static char g_base[256], g_hdr[HEADER_SIZE], g_status[416] = "error Jellyfin is not configured";
static pthread_mutex_t g_endpoint = PTHREAD_MUTEX_INITIALIZER;
static _Thread_local char g_request_hdr[HEADER_SIZE];

const char *jf_status(void) { return g_status; }
int jf_error(const char *reason) {
    snprintf(g_status, sizeof g_status, "error %s", reason);
    if (g_log) g_log("jellyfin: %s", reason);
    return -1;
}
void jf_wipe(void *buf, size_t n) {
    volatile unsigned char *p = buf;
    while (n--) *p++ = 0;
}

const char *jf_base(void) { return g_base; }
const char *jf_headers(void) { return g_request_hdr; }

// The cover thread must use the header and URL from the same server during a login or reload.
static void request_base(char *out, size_t n) {
    pthread_mutex_lock(&g_endpoint);
    snprintf(out, n, "%s", g_base);
    memcpy(g_request_hdr, g_hdr, sizeof g_request_hdr);
    pthread_mutex_unlock(&g_endpoint);
}

static void trim(char *s, const char *chars) {
    size_t n = strlen(s);
    while (n && strchr(chars, s[n - 1])) s[--n] = 0;
}
static int is_key(const char *l, const char *k) {
    size_t kl = strlen(k);
    return !strncmp(l, k, kl) && l[kl] == '=';
}
static int key(const char *l, const char *k, char *out, size_t n) {
    if (!is_key(l, k)) return 0;
    snprintf(out, n, "%s", l + strlen(k) + 1);
    return 1;
}
static int credential_line(const char *l) {
    return is_key(l, "url") || is_key(l, "username") || is_key(l, "password") ||
           is_key(l, "api_key") || is_key(l, "token");
}

static int config_load(const char *path, struct config *c, char *password, int *has_password, int login) {
    FILE *f = fopen(path, "r");
    if (!f) {
        if (errno != ENOENT) return jf_error("could not read jellyfin.txt");
        if ((f = fopen(path, "wx"))) {
            fputs("# " APP_NAME ": set up Jellyfin in the phone app, or edit this file.\n"
                  "# url: the server, e.g. http://192.168.1.10:8096\n"
                  "# set username and password, or api_key from Jellyfin Dashboard -> API Keys\n"
                  "url=\nusername=\napi_key=\n"
                  "# optional: API key user (default: first user), playlist, folder or genre\n"
                  "user=\nplaylist=\nparent_id=\ngenre=\n"
                  "# limit: max tracks, 0 = all\nlimit=0\n", f);
            fclose(f);
        }
        return 0;
    }
    char l[1024];
    int invalid = 0, more = 0;
    while (fgets(l, sizeof l, f)) {
        int continuation = more;
        more = strlen(l) == sizeof l - 1 && l[sizeof l - 2] != '\n';
        trim(l, "\r\n");
        if (continuation || (login && credential_line(l))) continue;
        if (more && credential_line(l)) { invalid = 1; break; }
        if (is_key(l, "password")) {
            if (strlen(l + 9) > JF_PASS_MAX || strchr(l + 9, '\r')) { invalid = 1; break; }
            *has_password = key(l, "password", password, JF_PASS_MAX + 1);
        } else if (is_key(l, "username")) {
            if (strlen(l + 9) >= sizeof c->name) { invalid = 1; break; }
            key(l, "username", c->name, sizeof c->name);
        } else {
            trim(l, " \t");
            if ((is_key(l, "url") && strlen(l + 4) >= sizeof c->base) ||
                (is_key(l, "token") && strlen(l + 6) >= sizeof c->token)) { invalid = 1; break; }
            (void)(key(l, "url", c->base, sizeof c->base) || key(l, "api_key", c->key, sizeof c->key) ||
            key(l, "token", c->token, sizeof c->token) || key(l, "user", c->user, sizeof c->user) ||
            key(l, "playlist", c->playlist, sizeof c->playlist) || key(l, "parent_id", c->parent, sizeof c->parent) ||
            key(l, "genre", c->genre, sizeof c->genre));
            if (is_key(l, "limit")) c->limit = atoi(l + 6);
        }
    }
    jf_wipe(l, sizeof l);
    int failed = ferror(f);
    fclose(f);
    if (failed) return jf_error("could not read jellyfin.txt");
    return invalid ? jf_error("invalid field in jellyfin.txt") : 0;
}

static int save_token(const char *path, const struct config *c) {
    char tmp[512];
    if ((size_t)snprintf(tmp, sizeof tmp, "%s.XXXXXX", path) >= sizeof tmp) return jf_error("could not save Jellyfin token");
    FILE *in = fopen(path, "r");
    if (!in && errno != ENOENT) return jf_error("could not read jellyfin.txt");
    int fd = mkstemp(tmp);
    FILE *out = fd < 0 ? NULL : fdopen(fd, "w");
    int ok = out && fprintf(out, "url=%s\nusername=%s\ntoken=%s\n", c->base, c->name, c->token) >= 0;
    char l[1024];
    int more = 0, skip_line = 0;
    while (ok && in && fgets(l, sizeof l, in)) {
        if (!more) skip_line = credential_line(l);
        more = strlen(l) == sizeof l - 1 && l[sizeof l - 2] != '\n';
        if (!skip_line) ok = fputs(l, out) >= 0;
    }
    jf_wipe(l, sizeof l);
    if (in) { ok = ok && !ferror(in); fclose(in); }
    if (out) { if (fclose(out)) ok = 0; }
    else if (fd >= 0) close(fd);
    if (ok && !rename(tmp, path)) return 0;
    if (fd >= 0) unlink(tmp);
    return jf_error("could not save Jellyfin token");
}

static char *get(const char *base, const char *hdr, const char *path, size_t max, int *code) {
    char url[1400];
    snprintf(url, sizeof url, "%s%s", base, path);
    uint8_t *b = NULL; size_t n = 0;
    int r = net_get(url, hdr, &b, &n, max, NULL);
    if (code) *code = r;
    if (r) { if (g_log) g_log("jellyfin: GET %s -> %d %s", path, r, net_why); return NULL; }
    return (char *)b;
}

static char *quote(char *out, const char *in) {
    static const char hex[] = "0123456789abcdef";
    *out++ = '"';
    for (; *in; in++) {
        unsigned char c = (unsigned char)*in;
        if (c < 0x20) {
            memcpy(out, "\\u00", 4); out += 4;
            *out++ = hex[c >> 4]; *out++ = hex[c & 15];
        } else {
            if (c == '"' || c == '\\') *out++ = '\\';
            *out++ = (char)c;
        }
    }
    *out++ = '"'; *out = 0;
    return out;
}

static int read_field(const char *obj, const char *key_name, char *out, size_t n) {
    const char *v = json_field(obj, key_name);
    const char *end = v ? json_str(v, out, n) : NULL;
    if (!end || (size_t)(end - v - 2) >= n) out[0] = 0;
    return out[0] != 0;
}
static int valid_id(const char *s) {
    return *s && s[strspn(s, "0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ-_")] == 0;
}

static int auth_error(int code, const char *denied) {
    if (code < 0 && code != NET_ETOOBIG) return jf_error("Jellyfin server unreachable");
    if (code == 401 || code == 403) return jf_error(denied);
    return jf_error("unexpected Jellyfin authentication response");
}

static int authenticate(struct config *c, const char *password) {
    char url[sizeof c->base + 32], body[6 * (sizeof c->name + JF_PASS_MAX) + 24];
    snprintf(url, sizeof url, "%s/Users/AuthenticateByName", c->base);
    char *end = quote(stpcpy(body, "{\"Username\":"), c->name);
    end = quote(stpcpy(end, ",\"Pw\":"), password);
    strcpy(end, "}");
    uint8_t *reply;
    static const char headers[] = "Authorization: " CLIENT_AUTH "\r\n"
                                  "X-Emby-Authorization: " CLIENT_AUTH "\r\n"
                                  "Content-Type: application/json\r\n";
    int r = net_post(url, headers, body, &reply, 1 << 20);
    jf_wipe(body, sizeof body);
    if (r) {
        g_log("jellyfin: POST /Users/AuthenticateByName -> %d %s", r, net_why);
        return auth_error(r, r == 403 ? "Jellyfin denied sign-in" : "wrong Jellyfin username or password");
    }
    const char *obj = (const char *)reply, *user = json_field(obj, "User");
    int ok = read_field(obj, "AccessToken", c->token, sizeof c->token) && valid_id(c->token) &&
             user && read_field(user, "Id", c->uid, sizeof c->uid) && valid_id(c->uid);
    jf_wipe(reply, strlen((char *)reply));
    free(reply);
    return ok ? 0 : jf_error("Jellyfin login response has no usable token or user ID");
}

static void urlenc(const char *in, char *out, size_t n) {
    static const char hx[] = "0123456789ABCDEF";
    size_t o = 0;
    for (; *in && o + 4 < n; in++) {
        unsigned char c = (unsigned char)*in;
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' || c == '~')
            out[o++] = (char)c;
        else { out[o++] = '%'; out[o++] = hx[c >> 4]; out[o++] = hx[c & 15]; }
    }
    out[o] = 0;
}

struct user_find { const char *want; char id[64], name[128]; };
static int user_cb(const jf_item *it, void *ud) {
    struct user_find *u = ud;
    int wanted = u->want[0] && !strcasecmp(it->name, u->want);
    if (!u->id[0] || wanted) {
        snprintf(u->id, sizeof u->id, "%s", it->id);
        snprintf(u->name, sizeof u->name, "%.127s", it->name);
    }
    return wanted;
}
static int first_cb(const jf_item *it, void *ud) { snprintf(ud, 64, "%s", it->id); return 1; }

static int connect_user(struct config *c) {
    snprintf(c->hdr, sizeof c->hdr, "Authorization: " CLIENT_AUTH ", Token=\"%s\"\r\n", c->token[0] ? c->token : c->key);
    if (c->uid[0]) return 0;   // AuthenticateByName already identified the user
    int code;
    char *body = get(c->base, c->hdr, c->token[0] ? "/Users/Me" : "/Users", 1 << 20, &code);
    if (!body) return auth_error(code, c->token[0] ? "Jellyfin session expired; sign in again" : "Jellyfin rejected the API key");
    if (c->token[0]) {
        read_field(body, "Id", c->uid, sizeof c->uid);
        if (!c->name[0]) read_field(body, "Name", c->name, sizeof c->name);
    } else {
        struct user_find u = { .want = c->user };
        json_items(body, 1, user_cb, &u);
        snprintf(c->uid, sizeof c->uid, "%s", u.id);
        snprintf(c->name, sizeof c->name, "%s", u.name);
    }
    free(body);
    if (!valid_id(c->uid)) return jf_error("Jellyfin returned no usable user");
    return 0;
}

static int list_audio(const struct config *c, int (*cb)(const jf_item *, void *), void *ud, int max) {
    char parent[64], q[256], path[1024], filt[512] = "";
    snprintf(parent, sizeof parent, "%s", c->parent);
    if (!parent[0] && c->playlist[0]) {
        urlenc(c->playlist, q, sizeof q);
        snprintf(path, sizeof path, "/Items?userId=%s&IncludeItemTypes=Playlist&Recursive=true&SearchTerm=%s&Limit=5", c->uid, q);
        char *b = get(c->base, c->hdr, path, 1 << 20, NULL);
        if (b) { json_items(b, 0, first_cb, parent); free(b); }
        if (!parent[0]) { g_log("jellyfin: playlist \"%s\" not found", c->playlist); return -1; }
        g_log("jellyfin: playlist \"%s\" = %s", c->playlist, parent);
    }
    if (parent[0]) snprintf(filt, sizeof filt, "&ParentId=%s", parent);
    if (c->genre[0]) {
        urlenc(c->genre, q, sizeof q);
        size_t fl = strlen(filt);
        snprintf(filt + fl, sizeof filt - fl, "&Genres=%s", q);
    }
    int limit = c->limit <= 0 || c->limit > max ? max : c->limit;
    // playlists keep their own order; the library goes artist / album / track
    const char *sort = parent[0] ? "" : "&SortBy=AlbumArtist,Album,ParentIndexNumber,IndexNumber,SortName";
    const char *common = "&IncludeItemTypes=Audio&Recursive=true&EnableImages=false&EnableUserData=false&Fields=AlbumArtist";
    snprintf(path, sizeof path, "/Items?userId=%s%s%s%s&Limit=%d", c->uid, common, filt, sort, limit);
    char *b = get(c->base, c->hdr, path, 16 << 20, NULL);
    if (!b) {   // servers before 10.9
        snprintf(path, sizeof path, "/Users/%s/Items?x=1%s%s%s&Limit=%d", c->uid, common, filt, sort, limit);
        b = get(c->base, c->hdr, path, 16 << 20, NULL);
    }
    if (!b) return -1;
    int n = json_items(b, 0, cb, ud);
    free(b);
    return n;
}

int jf_load_library(const char *path, jf_log_fn log, const char *login, int (*cb)(const jf_item *, void *), void *ud, int max) {
    struct config c = {0};
    char password[JF_PASS_MAX + 1] = "";
    int has_password = 0, n = -1;
    g_log = log;
    if (config_load(path, &c, password, &has_password, login != NULL)) goto done;
    if (login) {
        const char *u = strchr(login, '\t'), *p = u ? strchr(u + 1, '\t') : NULL;
        if (!p || u == login || (size_t)(u - login) >= sizeof c.base || p == u + 1 ||
            (size_t)(p - u - 1) >= sizeof c.name || strlen(p + 1) > JF_PASS_MAX || strpbrk(login, "\r\n")) {
            jf_error("invalid Jellyfin login fields"); goto done;
        }
        snprintf(c.base, sizeof c.base, "%.*s", (int)(u - login), login);
        snprintf(c.name, sizeof c.name, "%.*s", (int)(p - u - 1), u + 1);
        strcpy(password, p + 1);
        c.token[0] = c.key[0] = 0;
        has_password = 1;
    }

    if (!c.base[0] || (!c.token[0] && !c.key[0] && (!c.name[0] || !has_password))) {
        jf_error("Jellyfin is not configured"); goto done;
    }
    char *host = !strncmp(c.base, "http://", 7) ? c.base + 7 : !strncmp(c.base, "https://", 8) ? c.base + 8 : NULL;
    size_t host_len = host ? strcspn(host, "/") : 0;
    if (!host_len || strpbrk(c.base, " \t\r\n?#\\") || memchr(host, '@', host_len) || strpbrk(c.name, "\r\n")) {
        jf_error("enter an http:// or https:// Jellyfin server URL and a valid username"); goto done;
    }
    trim(host, "/");

    if (!c.token[0] && !c.key[0] && authenticate(&c, password)) goto done;
    if (c.token[0] && !valid_id(c.token)) { jf_error("invalid Jellyfin token; sign in again"); goto done; }
    if (connect_user(&c)) goto done;
    if (!login && c.token[0] && has_password && save_token(path, &c)) goto done;

    n = list_audio(&c, cb, ud, max);
    if (n < 0) { jf_error("could not load the Jellyfin library"); goto done; }
    if (login && save_token(path, &c)) { n = -1; goto done; }

    pthread_mutex_lock(&g_endpoint);
    memcpy(g_base, c.base, sizeof g_base);
    memcpy(g_hdr, c.hdr, sizeof g_hdr);
    pthread_mutex_unlock(&g_endpoint);
    const char *name = c.name[0] ? c.name : c.token[0] ? "Jellyfin user" : "API key";
    snprintf(g_status, sizeof g_status, "ok %s@%.*s", name, (int)host_len, host);
done:
    jf_wipe(password, sizeof password);
    jf_wipe(&c, sizeof c);
    return n;
}

void jf_audio_wav_url(const char *id, int rate, int start_s, char *out, size_t n) {
    // static=false: always transcode, so the format is the same whatever the source file is; startTimeTicks: 100 ns
    char base[sizeof g_base];
    request_base(base, sizeof base);
    int k = snprintf(out, n, "%s/Audio/%s/stream.wav?static=false&container=wav&audioCodec=pcm_s16le"
                     "&audioSampleRate=%d&audioChannels=2&maxAudioChannels=2&deviceId=%s-ps5",
                     base, id, rate, APP_NAME);
    if (start_s > 0 && k > 0 && (size_t)k < n) snprintf(out + k, n - (size_t)k, "&startTimeTicks=%lld", start_s * 10000000LL);
}
void jf_image_url(const char *id, int size, char *out, size_t n) {
    char base[sizeof g_base];
    request_base(base, sizeof base);
    snprintf(out, n, "%s/Items/%s/Images/Primary?fillWidth=%d&fillHeight=%d&format=Jpg&quality=92", base, id, size, size);
}
