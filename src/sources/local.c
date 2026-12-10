// local.c - the local files source: MP3 / FLAC / WAV / Ogg Vorbis from the console's drive or a USB drive.
//   DATA_DIR/music/ and USB:/music/ (any depth: Artist/Album/01 Title.flac works best), USB:/radio/ and
//   /data/gta6-fm/ (where GTA6-FM and VI-Patch take music, same files). A track's key is its path; its album key
//   its folder, where cover.jpg / folder.jpg / front.jpg (or .png) is its cover when the file has none.
// Copyright (C) 2026 hadobedo. GPL-3.0-or-later (see LICENSE).
#include <ctype.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <sys/stat.h>

#include "source.h"
#include "decode.h"
#include "tags.h"
#include "../config.h"

#define PATHN 500          // longer paths are skipped (the player keeps keys in 512 bytes)
#define DEPTH 6
#define IMG_MAX (8u << 20)

struct ent { char *path; int root, dirlen; };   // dirlen: the folder part of path
static struct ent *g_e;
static int g_ne, g_cap, g_max;
static char g_status[160] = "not loaded";

static void add_ent(const char *path, int root) {
    if (g_ne >= g_max) return;
    if (g_ne == g_cap) {
        int c = g_cap ? g_cap * 2 : 256;
        struct ent *n = realloc(g_e, (size_t)c * sizeof *n);
        if (!n) return;
        g_e = n; g_cap = c;
    }
    char *p = strdup(path);
    if (!p) return;
    g_e[g_ne++] = (struct ent){ p, root, (int)(strrchr(p, '/') - p) };
}
static void scan(const char *dir, int root, int depth) {
    DIR *d = opendir(dir);
    if (!d) return;
    struct dirent *e;
    char p[PATHN + 2];
    while ((e = readdir(d)) && g_ne < g_max) {
        if (e->d_name[0] == '.') continue;
        if (snprintf(p, sizeof p, "%s/%s", dir, e->d_name) > PATHN) continue;
        int isdir = e->d_type == DT_DIR, isreg = e->d_type == DT_REG;
        if (e->d_type == DT_UNKNOWN || e->d_type == DT_LNK) {
            struct stat st;
            if (stat(p, &st)) continue;
            isdir = S_ISDIR(st.st_mode); isreg = S_ISREG(st.st_mode);
        }
        if (isdir) { if (depth > 0) scan(p, root, depth - 1); }
        else if (isreg && dec_kind(e->d_name) != DEC_NONE) add_ent(p, root);
    }
    closedir(d);
}

static int ent_cmp(const void *a, const void *b) {   // by root, then folder, then file name (track numbers come later)
    const struct ent *x = a, *y = b;
    if (x->root != y->root) return x->root - y->root;
    int n = x->dirlen < y->dirlen ? x->dirlen : y->dirlen, c = strncmp(x->path, y->path, (size_t)n);
    if (c) return c;
    if (x->dirlen != y->dirlen) return x->dirlen - y->dirlen;
    return strcasecmp(x->path + x->dirlen, y->path + y->dirlen);
}

// A file name without tags: "01 - Artist - Title.mp3", "01. Title.flac", "Title.ogg"
static void from_name(const char *name, tag_info *t) {
    char b[256];
    snprintf(b, sizeof b, "%s", name);
    char *dot = strrchr(b, '.');
    if (dot) *dot = 0;
    char *s = b;
    if (isdigit((unsigned char)s[0])) {
        char *q = s;
        while (isdigit((unsigned char)*q) && q - s < 3) q++;
        if (*q == ' ' || *q == '.' || *q == '-' || *q == '_') {
            if (!t->track_no) t->track_no = atoi(s);
            while (*q == ' ' || *q == '.' || *q == '-' || *q == '_') q++;
            if (*q) s = q;
        }
    }
    char *sep = strstr(s, " - ");
    if (sep && !t->artist[0]) { *sep = 0; snprintf(t->artist, sizeof t->artist, "%s", s); s = sep + 3; }
    if (!t->title[0]) snprintf(t->title, sizeof t->title, "%s", s);
}

static const char *g_root_dir[24];
static int l_load(src_log_fn log, const char *login, src_add_fn add, void *ud, int max) {
    static char usb[16][32];
    int nr = 0;
    g_root_dir[nr++] = DATA_DIR "/music";
    for (int u = 0; u < 8; u++) {
        snprintf(usb[u * 2], sizeof usb[0], "/mnt/usb%d/music", u);
        snprintf(usb[u * 2 + 1], sizeof usb[0], "/mnt/usb%d/radio", u);
        g_root_dir[nr++] = usb[u * 2];
        g_root_dir[nr++] = usb[u * 2 + 1];
    }
    g_root_dir[nr++] = "/data/gta6-fm";
    { struct stat st; if (stat(DATA_DIR "/music", &st)) mkdir(DATA_DIR "/music", 0777); }   // (where to put files)

    time_t t0 = time(NULL);
    g_ne = 0; g_max = max;
    for (int r = 0; r < nr; r++) scan(g_root_dir[r], r, r == nr - 1 ? 0 : DEPTH);   // (gta6-fm: only its top folder)
    qsort(g_e, (size_t)g_ne, sizeof *g_e, ent_cmp);

    // tags, then within each folder: by disc order (track number), files without one after
    tag_info *ti = calloc((size_t)(g_ne ? g_ne : 1), sizeof *ti);
    if (!ti) { snprintf(g_status, sizeof g_status, "out of memory"); goto out; }
    for (int i = 0; i < g_ne; i++) {
        const char *path = g_e[i].path, *name = path + g_e[i].dirlen + 1;
        tag_info *t = &ti[i];
        tags_read(path, t);
        if (!t->title[0] || !t->artist[0]) from_name(name, t);
        // folders as the album and the artist: .../Artist/Album/file (not the root folder itself)
        size_t rl = strlen(g_root_dir[g_e[i].root]);
        if (!t->album[0] && (size_t)g_e[i].dirlen > rl) {
            const char *a = path + g_e[i].dirlen;
            while (a > path && a[-1] != '/') a--;
            snprintf(t->album, sizeof t->album, "%.*s", (int)(path + g_e[i].dirlen - a), a);
            if (!t->artist[0] && (size_t)(a - 1 - path) > rl) {
                const char *ar = a - 1;
                while (ar > path && ar[-1] != '/') ar--;
                snprintf(t->artist, sizeof t->artist, "%.*s", (int)(a - 1 - ar), ar);
            }
        }
    }
    for (int i = 0; i < g_ne; ) {   // sort each folder's run by track number (stable on the name order)
        int j = i;
        while (j < g_ne && g_e[j].root == g_e[i].root && g_e[j].dirlen == g_e[i].dirlen && !strncmp(g_e[j].path, g_e[i].path, (size_t)g_e[i].dirlen)) j++;
        for (int a = i + 1; a < j; a++)
            for (int b = a; b > i; b--) {
                int x = ti[b - 1].track_no ? ti[b - 1].track_no : 1 << 30, y = ti[b].track_no ? ti[b].track_no : 1 << 30;
                if (x <= y) break;
                tag_info tt = ti[b]; ti[b] = ti[b - 1]; ti[b - 1] = tt;
                struct ent te = g_e[b]; g_e[b] = g_e[b - 1]; g_e[b - 1] = te;
            }
        i = j;
    }
    int n = 0;
    char dir[PATHN + 2];
    for (int i = 0; i < g_ne; i++) {
        snprintf(dir, sizeof dir, "%.*s", g_e[i].dirlen, g_e[i].path);
        src_item it = { g_e[i].path, dir, ti[i].title, ti[i].artist, ti[i].album, ti[i].track_no, ti[i].secs };
        if (add(&it, ud)) break;
        n++;
    }
    free(ti);
    {
        int ndata = 0, nusb = 0, nold = 0;
        for (int i = 0; i < n; i++) { if (g_e[i].root == 0) ndata++; else if (g_e[i].root == nr - 1) nold++; else nusb++; }
        snprintf(g_status, sizeof g_status, n ? "%d files (console %d, USB %d, gta6-fm %d)" : "no music files in " DATA_DIR "/music or USB:/music",
                 n, ndata, nusb, nold);
        if (log) log("local: %s in %d s", g_status, (int)(time(NULL) - t0));
    }
out:
    for (int i = 0; i < g_ne; i++) free(g_e[i].path);
    g_ne = 0;
    return n ? n : -1;
}
static const char *l_status(void) { return g_status; }

static void *l_open(const char *key, int start_s, char *why, int wn) { return dec_open(key, start_s, why, wn); }
static long l_read(void *h, int16_t *out, long frames) { return dec_read(h, out, frames); }
static void l_info(void *h, char *out, int n) { dec_info(h, out, n); }
static void l_close(void *h) { dec_close(h); }

static uint8_t *read_file(const char *p, size_t *len) {
    FILE *f = fopen(p, "rb");
    if (!f) return NULL;
    uint8_t *b = NULL;
    long n = fseek(f, 0, SEEK_END) ? -1 : ftell(f);
    if (n > 0 && (unsigned long)n <= IMG_MAX && !fseek(f, 0, SEEK_SET) && (b = malloc((size_t)n))) {
        if (fread(b, 1, (size_t)n, f) != (size_t)n) { free(b); b = NULL; }
        else *len = (size_t)n;
    }
    fclose(f);
    return b;
}
static uint8_t *l_cover(const char *key, const char *album_key, size_t *len) {
    uint8_t *b = tags_picture(key, len);
    if (b || !album_key || !album_key[0]) return b;
    static const char *names[] = { "cover", "folder", "front", "album", "albumart", NULL };
    DIR *d = opendir(album_key);
    if (!d) return NULL;
    struct dirent *e;
    char best[PATHN + 2] = ""; int rank = 99;
    while ((e = readdir(d))) {
        const char *dot = strrchr(e->d_name, '.');
        if (!dot || (strcasecmp(dot, ".jpg") && strcasecmp(dot, ".jpeg") && strcasecmp(dot, ".png"))) continue;
        size_t bl = (size_t)(dot - e->d_name);
        for (int k = 0; names[k] && k < rank; k++)
            if (strlen(names[k]) == bl && !strncasecmp(e->d_name, names[k], bl)) {
                if (snprintf(best, sizeof best, "%s/%s", album_key, e->d_name) <= PATHN) rank = k;
                break;
            }
    }
    closedir(d);
    return rank < 99 ? read_file(best, len) : NULL;
}

const source src_local = { "local", "Local files", l_load, l_status, l_open, l_read, l_info, l_close, l_cover, NULL };
