// FruityMusic - the radio payload's remote in the GTA VI phone (FruitBasket app, see docs/apps.md; pages and values:
// layout.py).
// Talks to the radio payload over UDP 127.0.0.1:9112 (PROTOCOL.md): "np" (now playing), "upnext" / "lib" / "albums" /
// "artists" / "album" (lists), "src" (sources), "play" / "playq" / "playalbum" / "enqueue" / "enqueuealbum", "pause", ...
// Values (bound in layout.py):  int 0 elapsed ms, int 1 length ms, int 2 bit 0 playing, bit 1 shuffle
//                               (bit 2: Triangle on the home screen opens us; off while <dir>/triangle-off exists)
//                               text 0 title, text 1 artist, text 2 the list of the page on screen
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include "phone.h"
#include "app_gen.h"

#define ROWS 6          // layout.py ROWS
#define SRC_ROWS 3      // Sources: list_rows(False, 3)
enum { P_NOW, P_LIBRARY, P_BROWSE, P_UPNEXT, P_RADIO, P_SETTINGS, P_SOURCES };   // layout.py pages
// a row is two lines: the title (text 2, white), then the artist (text 3, grey, a label under the first). The cuts keep
// a page under the 511 bytes of a text: 7 x (48 + 10 of line breaks) + the range line, 7 x (40 + 10)
#define TITLE_CHARS 24
#define TITLE_BYTES 48
#define ARTIST_CHARS 24
#define ARTIST_BYTES 40

static int g_us = -1;
static int radio_cmd(const char *cmd, char *reply, size_t rn) {
    if (g_us < 0) { g_us = socket(AF_INET, SOCK_DGRAM, 0); if (g_us < 0) return -1;
        struct timeval tv = {0, 300000}; setsockopt(g_us, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv); }
    struct sockaddr_in a; memset(&a, 0, sizeof a); a.sin_family = AF_INET; a.sin_port = htons(9112); a.sin_addr.s_addr = htonl(0x7f000001);
    if (reply) { char junk[64]; while (recv(g_us, junk, sizeof junk, MSG_DONTWAIT) > 0) {} }
    if (sendto(g_us, cmd, strlen(cmd), 0, (struct sockaddr *)&a, sizeof a) < 0) return -1;
    if (!reply) return 0;
    ssize_t n = recv(g_us, reply, rn - 1, 0); if (n <= 0) { reply[0] = 0; return -1; }
    reply[n] = 0; return 0;
}

// elapsed time between radio polls: elapsed = now - anchor while playing (re-anchored when the radio disagrees)
static int g_el = -1, g_tot = -1, g_playing; static double g_anchor, g_tnp, g_tlist;
static void track_time(int el, int tot, int playing, double t) {
    if (tot <= 0 || el < 0) { g_el = g_tot = -1; phone_int(0, 0); phone_int(1, 0); return; }
    double pred = t - g_anchor;
    if (!g_playing || !playing || g_tot != tot || pred < el - 1.2 || pred > el + 1.2) g_anchor = t - el - (playing ? 0.5 : 0);
    g_el = el; g_tot = tot;
}
static void clean(char *d, const char *s, size_t n) {   // copy without ~game text codes~
    size_t k = 0; for (; *s && k + 1 < n; s++) if (*s != '~') d[k++] = *s; d[k] = 0; }
static void split(const char *s, char *artist, char *title, size_t n) {   // "Artist - Title"
    const char *dash = strstr(s, " - ");
    if (dash) { char ar[160]; size_t an = (size_t)(dash - s); if (an > sizeof ar - 1) an = sizeof ar - 1; memcpy(ar, s, an); ar[an] = 0;
        clean(artist, ar, n); clean(title, dash + 3, n); }
    else { clean(title, s[0] ? s : "Nothing playing", n); artist[0] = 0; }
}

// the speaker settings (Settings page): the radio's "spk" reply "foot <0|1> out <tv|pad|both> padcar <0|1> vol <n> sync <ms> svc <0|1>"
static int g_foot = 1, g_padcar, g_sync, g_pocket, g_vol = 60, g_mode, g_radio = -1;
static char g_delay_tx[32] = " ", g_status[160] = " ", g_station[64], g_footout[32] = " ";   // texts shown per page (page_texts)
static int g_idle;   // the radio holds our track (another station, radio off, the pause menu)
static int g_page; static char g_out[8] = "tv";
static void speaker_poll(void) {
    char r[200], out[8] = "", tx[96]; int foot, padcar, vol, sync, svc = 0, lead = 0, pocket = 0, mode = 0, radio = -1;
    if (radio_cmd("spk", r, sizeof r) || sscanf(r, "foot %d out %7s padcar %d vol %d sync %d svc %d carlead %d pocket %d mode %d radio %d",
                                                &foot, out, &padcar, &vol, &sync, &svc, &lead, &pocket, &mode, &radio) < 5) {
        snprintf(g_footout, sizeof g_footout, "Radio not running"); snprintf(g_delay_tx, sizeof g_delay_tx, " "); snprintf(g_status, sizeof g_status, " "); return;
    }
    g_foot = foot; g_padcar = padcar; g_sync = sync; g_pocket = pocket; g_vol = vol; g_mode = mode; g_radio = radio;
    snprintf(g_out, sizeof g_out, "%s", out);
    snprintf(g_footout, sizeof g_footout, "%s", !foot ? "Off" : !strcmp(out, "both") ? "TV + Controller" : !strcmp(out, "pad") ? "Controller" : "TV");
    if (sync < 0) snprintf(g_delay_tx, sizeof g_delay_tx, "%d ms", -sync);
    else if (sync > 0) snprintf(g_delay_tx, sizeof g_delay_tx, "TV %d ms", sync);
    else snprintf(g_delay_tx, sizeof g_delay_tx, "Off");
    // the status line (Now Playing): where the radio plays and through what
    const char *fo = !strcmp(out, "both") ? "TV + Controller" : !strcmp(out, "pad") ? "Controller" : "TV";
    if (g_station[0]) snprintf(g_status, sizeof g_status, "Game radio \xc2\xb7 %s \xc2\xb7 %s", g_station,
                               padcar == 2 ? "Controller" : padcar ? "TV + Controller" : "TV");
    else if (mode == 1) snprintf(g_status, sizeof g_status, "On foot \xc2\xb7 %s", fo);
    else if (mode == 2 || (radio == 1 && !g_idle)) snprintf(g_status, sizeof g_status, "In a vehicle \xc2\xb7 %s",
                                                             padcar == 2 ? "Controller" : padcar ? "TV + Controller" : "TV");
    else if (!foot && radio != 1) snprintf(g_status, sizeof g_status, "On foot: off \xc2\xb7 plays in vehicles");
    else if (g_idle) snprintf(g_status, sizeof g_status, radio == 1 ? "Held while another station plays" : "Held \xc2\xb7 nothing is listening");
    else snprintf(g_status, sizeof g_status, "%s", radio < 0 ? "Waiting for the game" : !foot ? "On foot: off \xc2\xb7 plays in vehicles" : "Ready");
    (void)tx;
}
static const char *src_name(const char *id) {
    return !strcmp(id, "jellyfin") ? "Jellyfin" : !strcmp(id, "plex") ? "Plex" : !strcmp(id, "local") ? "Local files" : id; }
// the Library's views: Songs, Albums, Artists; inside an artist (its albums) or an album (its tracks) the first row goes back
static int g_view = 1;                          // 0 artists, 1 albums, 2 songs (the Library's cells, in order)
static int g_in_art = -1, g_in_alb = -1;        // the artist / album shown inside (-1: none)
static int g_off_art, g_off_top;                // the offsets to go back to: the artist's albums, the top list
static char g_art_name[64], g_alb_name[64];
static const char *lib_view_name(void) {   // the Browse page's title
    return g_in_alb >= 0 ? g_alb_name : g_in_art >= 0 ? g_art_name : g_view == 0 ? "Artists" : g_view == 1 ? "Albums" : "Songs"; }
static void src_summary(char *sv, size_t n) {   // "Jellyfin 2397 · Plex 4 · Local files 4"
    static char r[1400]; size_t o = 0; sv[0] = 0;
    if (radio_cmd("src", r, sizeof r) || !r[0]) { snprintf(sv, n, "The radio is not running"); return; }
    for (char *l = strtok(r, "\n"); l; l = strtok(NULL, "\n")) {
        char id[16]; int on = 0, k = -1;
        if (sscanf(l, "%15[^\t]\t%d\t%d", id, &on, &k) == 3 && on && k >= 0 && o < n - 40)
            o += (size_t)snprintf(sv + o, n - o, "%s%s %d", o ? " \xc2\xb7 " : "", src_name(id), k);
    }
    if (!sv[0]) snprintf(sv, n, "No music yet: choose a source");
}
static void page_texts(void) {   // the slots shared between pages (layout.py: which page shows which)
    char v[300];
    if (g_page == P_NOW) { phone_text(2, g_status); snprintf(v, sizeof v, "%d%%", g_vol); phone_text(4, v); }
    else if (g_page == P_LIBRARY) { src_summary(v, sizeof v); phone_text(2, v); }
    else if (g_page == P_BROWSE) phone_text(4, lib_view_name());
    else if (g_page == P_SETTINGS) { phone_text(4, g_delay_tx); phone_text(5, g_footout); src_summary(v, sizeof v); phone_text(2, v); }
}
static int g_tri = 1;   // Triangle opens us (the switch on page 0)
static int g_widget = 1;   // the home screen widget (the card) shown; off while <dir>/widget-off exists
static int bits(void) {   // INT(2) above bits 0, 1: the switches (layout.py STATE); padcar 2 = the controller alone in the car
    return g_tri << 2 | g_widget << 3 | g_foot << 4 | (g_padcar > 0) << 5 | g_pocket << 6 | (g_padcar == 2) << 7; }
static char g_tri_off[160];
static char g_light_on[160]; static int g_light;   // <phone dir>/light: light mode (the Dark switch off)
static char g_widget_off[160];
static void now_playing(double t) {
    char st[600] = {0}, title[160], artist[160], state[16] = {0};
    int el = -1, tot = -1, pos = 0, cur = 0, nt = 0, vol = 0, sh = 0, nq = 0;
    // np: "<elapsed s> <length s> <state> <cur>/<n> vol <v> sh <0|1> q <queued> <artist - title>"
    if (!radio_cmd("np", st, sizeof st) && st[0] && sscanf(st, "%d %d %15s %d/%d vol %d sh %d q %d %n", &el, &tot, state, &cur, &nt, &vol, &sh, &nq, &pos) >= 8 && pos) {}
    else if (!radio_cmd("status", st, sizeof st) && st[0]) {          // an older radio: "<state> <cur>/<n> vol <v> mode <m> <title>"
        char mode[16]; el = tot = -1; pos = 0;
        if (sscanf(st, "%15s %d/%d vol %d mode %15s %n", state, &cur, &nt, &vol, mode, &pos) < 5 || !pos) pos = (int)strlen(st);
    } else {
        phone_require(0, 0);   // no radio (for 3 s: the Needs screen)
        phone_text(0, "FruityMusic"); phone_text(1, "The radio is not running");
        phone_int(0, 0); phone_int(1, 0); phone_int(2, bits()); g_el = g_tot = -1; return;
    }
    phone_require(0, 1);
    split(st + pos, artist, title, sizeof title);
    char gs[400];   // pocket radio: the car plays a game station: "<elapsed ms> <length ms> <station>\t<title>\t<artist>"
    if (!radio_cmd("gs", gs, sizeof gs) && gs[0] != '-' && sscanf(gs, "%d %d %n", &el, &tot, &pos) >= 2 && pos) {
        char *sn = gs + pos, *ti = strchr(sn, '\t'), *ar = ti ? strchr(ti + 1, '\t') : NULL;
        if (ti) *ti++ = 0;
        if (ar) *ar++ = 0;
        clean(title, ti && *ti ? ti : sn, sizeof title);
        snprintf(g_station, sizeof g_station, "%.60s", sn);
        if (ar && *ar) { char a2[160]; clean(a2, ar, sizeof a2); snprintf(artist, sizeof artist, "%.100s \xc2\xb7 %.50s", a2, sn); }
        else clean(artist, ti && *ti ? sn : " ", sizeof artist);
        track_time(el / 1000, tot > 0 ? tot / 1000 : -1, 1, t);
        g_playing = 1;
        phone_text(0, title); phone_text(1, artist);
        phone_int(2, 1 | sh << 1 | bits());
        return;
    }
    if (!nt) { snprintf(title, sizeof title, "No music yet"); snprintf(artist, sizeof artist, "Library \xe2\x80\xba Music sources"); }   // a fresh install / server not reached
    int playing = !strcmp(state, "playing");   // "idle": nobody hears it (another station, radio off, the pause menu): held
    g_station[0] = 0; g_idle = !strcmp(state, "idle");
    track_time(el, tot, playing, t);
    g_playing = playing;
    phone_text(0, title); phone_text(1, artist); phone_int(2, playing | sh << 1 | bits());
}

// ---- the lists (Browse, Up Next, Radio, Sources): ROWS rows of texts 2 + 3, rows map to radio entries ----
static int g_off[8], g_total;
// row i: 'q' queue entry / 'o' track (index) / 'a' album / 'r' artist / 't' an album's track (g_idx: the track,
// g_pos_in: its place in the album) / 'b' back / 's' station / 'S' source (g_idx: its line in "src"), 0 = empty
static char g_kind[ROWS]; static int g_idx[ROWS], g_pos_in[ROWS];
static char g_src_id[ROWS][16]; static int g_src_on[ROWS];
static char g_name[ROWS][64];   // an album / artist row's name (the Back row's text once opened)
static size_t prefix(const char *s, size_t chars, size_t bytes) {   // bytes of the longest prefix of whole UTF-8
    size_t k = 0, c = 0, best = 0;                                     // characters within both limits
    for (;; k++) {
        if (!s[k] || ((unsigned char)s[k] & 0xc0) != 0x80) { if (k > bytes || c > chars) break; best = k; if (!s[k]) break; c++; }
    }
    return best;
}
static void cut(char *d, const char *s, size_t chars, size_t bytes) {   // s within chars characters / bytes bytes, "..." when cut
    size_t k = prefix(s, chars, bytes);
    if (!s[k]) { memcpy(d, s, k + 1); return; }
    k = prefix(s, chars - 1, bytes - 3); while (k && s[k - 1] == ' ') k--;
    memcpy(d, s, k); memcpy(d + k, "\xe2\x80\xa6", 4);
}
static void row_for(char *ta, char *aa, const char *entry, int queued) {   // a row's title and artist, cut to fit
    char artist[160], title[160], t[200];
    split(entry, artist, title, sizeof title);
    snprintf(t, sizeof t, "%s%s", queued ? "\xe2\x99\xaa " : "", title);
    cut(ta, t, TITLE_CHARS, TITLE_BYTES); cut(aa, artist[0] ? artist : " ", ARTIST_CHARS, ARTIST_BYTES);
}
static char g_tune_msg[64];   // the Radio page's note on the tuned row (a failed tune) and until when
static double g_tune_until; static int g_tune_idx = -1;
static void stations_refresh(void) {   // Radio: the game's stations, ROWS at a time; "Playing" under the tuned one
    static char r[1500];
    char ti[512], ar[512]; size_t o = 0, q = 0; int cur = -1, n = 0, pos = 0, i = 0;
    memset(g_kind, 0, sizeof g_kind);
    if (radio_cmd("stations", r, sizeof r) || !strcmp(r, "-") || sscanf(r, "%d %d%n", &cur, &n, &pos) < 2) {
        phone_text(2, !strcmp(r, "-") ? "Waiting for the game's radio" : "The radio is not running"); phone_text(3, " "); g_total = 0; return; }
    g_total = n;
    char *p = strchr(r + pos, '\n'), *e = p ? p + 1 : NULL;
    int bad = g_tune_msg[0] && phone_now() < g_tune_until;
    for (int k = 0; e && k < g_off[P_RADIO] + ROWS; k++) {
        char *tab = strchr(e, '\t'); if (tab) *tab = 0;
        if (k >= g_off[P_RADIO]) {
            char ta[TITLE_BYTES + 4], aa[ARTIST_BYTES + 4], cl[64];
            clean(cl, e, sizeof cl); cut(ta, cl, TITLE_CHARS, TITLE_BYTES);
            cut(aa, k == cur ? "Playing" : " ", ARTIST_CHARS, ARTIST_BYTES);
            if (bad && k == g_tune_idx) cut(aa, g_tune_msg, ARTIST_CHARS, ARTIST_BYTES);
            g_kind[i] = 's'; g_idx[i] = k;
            o += (size_t)snprintf(ti + o, sizeof ti - o, "%s%s~n~ ", i ? "~n~" : "", ta);
            q += (size_t)snprintf(ar + q, sizeof ar - q, "%s ~n~%s", i ? "~n~" : "", aa);
            i++;
        }
        e = tab ? tab + 1 : NULL;
    }
    for (; i < ROWS && o < sizeof ti - 8; i++) o += (size_t)snprintf(ti + o, sizeof ti - o, "%s ~n~ ", i ? "~n~" : "");
    int a = g_off[P_RADIO] + 1, b = g_off[P_RADIO] + ROWS; if (b > n) b = n;
    if (n && o < sizeof ti - 24) snprintf(ti + o, sizeof ti - o, "~n~~n~%d\xe2\x80\x93%d of %d", a, b, n);
    phone_text(2, ti); phone_text(3, q ? ar : " ");
}
static void sources_refresh(void) {   // Sources: a row per source, "On · <status>" / "Off" under its name
    static char r[1400]; char ti[512], ar[512]; size_t o = 0, q = 0; int i = 0;
    memset(g_kind, 0, sizeof g_kind);
    if (radio_cmd("src", r, sizeof r) || !r[0]) { phone_text(2, "The radio is not running"); phone_text(3, " "); g_total = 0; return; }
    for (char *l = strtok(r, "\n"); l && i < SRC_ROWS; l = strtok(NULL, "\n")) {
        char id[16], st[300] = "", ta[TITLE_BYTES + 4], aa[ARTIST_BYTES + 4], sub[340]; int on = 0, n = -1;
        if (sscanf(l, "%15[^\t]\t%d\t%d\t%299[^\n]", id, &on, &n, st) < 3) continue;
        const char *s2 = !strncmp(st, "ok ", 3) ? st + 3 : !strncmp(st, "error ", 6) ? st + 6 : st;
        if (!on) snprintf(sub, sizeof sub, "Off");
        else if (n >= 0) snprintf(sub, sizeof sub, "On \xc2\xb7 %d tracks", n);
        else snprintf(sub, sizeof sub, "On \xc2\xb7 %.200s", s2);
        cut(ta, src_name(id), TITLE_CHARS, TITLE_BYTES); cut(aa, sub, ARTIST_CHARS, ARTIST_BYTES);
        g_kind[i] = 'S'; g_idx[i] = i; snprintf(g_src_id[i], sizeof g_src_id[i], "%s", id); g_src_on[i] = on;
        o += (size_t)snprintf(ti + o, sizeof ti - o, "%s%s~n~ ", i ? "~n~" : "", ta);
        q += (size_t)snprintf(ar + q, sizeof ar - q, "%s ~n~%s", i ? "~n~" : "", aa);
        i++;
    }
    g_total = i;
    for (; i < SRC_ROWS && o < sizeof ti - 8; i++) o += (size_t)snprintf(ti + o, sizeof ti - o, "%s ~n~ ", i ? "~n~" : "");
    phone_text(2, ti); phone_text(3, q ? ar : " "); phone_text(5, " ");
}
static void list_refresh(void) {   // text 2: titles (white), text 3: artists (grey); two labels over each other, a
    if (g_page == P_RADIO) { stations_refresh(); phone_text(5, " "); return; }   // blank line in each where the other has text (row i = lines 2i, 2i + 1)
    if (g_page == P_SOURCES) { sources_refresh(); return; }
    if (g_page != P_UPNEXT && g_page != P_BROWSE) return;
    char cmd[48], r[1500], ti[512], ar[512], rt[64]; size_t o = 0, q = 0, w = 0;   // rt: text 5, the right column ("›")
    int back = g_page == P_BROWSE && (g_in_alb >= 0 || g_in_art >= 0), per = ROWS - back, off = g_off[g_page];
    if (g_page == P_UPNEXT) snprintf(cmd, sizeof cmd, "upnext %d %d", off, ROWS);
    else if (g_in_alb >= 0) snprintf(cmd, sizeof cmd, "album %d %d %d", g_in_alb, off, per);
    else if (g_in_art >= 0) snprintf(cmd, sizeof cmd, "albums %d %d %d", off, per, g_in_art);
    else snprintf(cmd, sizeof cmd, "%s %d %d", g_view == 0 ? "artists" : g_view == 1 ? "albums" : "lib", off, per);
    memset(g_kind, 0, sizeof g_kind);
    if (radio_cmd(cmd, r, sizeof r) || !r[0]) { phone_text(2, "The radio is not running"); phone_text(3, " "); phone_text(5, " "); return; }
    g_total = atoi(r);
    int i = 0;
    if (back) {   // the way out: "< Artist" (an album opened from an artist) / "< Albums" / "< Artists"
        char t[96], ta[TITLE_BYTES + 4], aa[ARTIST_BYTES + 4];
        snprintf(t, sizeof t, "\xe2\x80\xb9 %s", g_in_alb >= 0 && g_in_art >= 0 ? g_art_name : g_view == 0 ? "Artists" : "Albums");
        cut(ta, t, TITLE_CHARS, TITLE_BYTES); cut(aa, g_in_alb >= 0 ? g_alb_name : g_art_name, ARTIST_CHARS, ARTIST_BYTES);
        g_kind[0] = 'b';
        o += (size_t)snprintf(ti + o, sizeof ti - o, "%s~n~ ", ta);
        q += (size_t)snprintf(ar + q, sizeof ar - q, " ~n~%s", aa);
        w += (size_t)snprintf(rt + w, sizeof rt - w, " ~n~ ");
        i = 1;
    }
    char *p = strchr(r, '\n');
    for (; p && i < ROWS; i++) {
        char *e = p + 1, *nl = strchr(e, '\n'); if (nl) *nl = 0;
        char *tab = strchr(e, '\t'), ta[TITLE_BYTES + 4] = " ", aa[ARTIST_BYTES + 4] = " ";
        char *tab2 = tab ? strchr(tab + 1, '\t') : NULL;
        if (tab && (e[0] == 'q' || e[0] == 'o') && !tab2) { g_kind[i] = e[0]; g_idx[i] = atoi(e + 1); row_for(ta, aa, tab + 1, e[0] == 'q'); }
        else if (tab && tab2 && strchr("art", e[0])) {   // "<kind><n>\t<line 1>\t<line 2>" ('t': "t<k> <track>")
            *tab2 = 0; char l1[160], l2[160];
            g_kind[i] = e[0];
            if (e[0] == 't') { g_pos_in[i] = atoi(e + 1); const char *sp = strchr(e, ' '); g_idx[i] = sp ? atoi(sp + 1) : -1; }
            else g_idx[i] = atoi(e + 1);
            clean(l1, tab + 1, sizeof l1); clean(l2, tab2 + 1, sizeof l2);
            snprintf(g_name[i], sizeof g_name[i], "%s", l1);
            cut(ta, l1, TITLE_CHARS, TITLE_BYTES); cut(aa, l2[0] ? l2 : " ", ARTIST_CHARS, ARTIST_BYTES);
        }
        o += (size_t)snprintf(ti + o, sizeof ti - o, "%s%s~n~ ", i ? "~n~" : "", ta);
        q += (size_t)snprintf(ar + q, sizeof ar - q, "%s ~n~%s", i ? "~n~" : "", aa);
        if (w < sizeof rt - 12) w += (size_t)snprintf(rt + w, sizeof rt - w, "%s%s~n~ ", i ? "~n~" : "", g_kind[i] == 'a' || g_kind[i] == 'r' ? "\xe2\x80\xba" : " ");
        p = nl; if (o >= sizeof ti - 1 || q >= sizeof ar - 1) break;
    }
    if (!g_total && i == back) {
        o += (size_t)snprintf(ti + o, sizeof ti - o, "%s%s~n~ ", back ? "~n~" : "", g_page == P_UPNEXT ? "Nothing up next" : "No music yet: see Sources in the Library");
        q += (size_t)snprintf(ar + q, sizeof ar - q, "%s ~n~ ", back ? "~n~" : ""); i++;
    }
    for (; i < ROWS && o < sizeof ti - 8; i++) o += (size_t)snprintf(ti + o, sizeof ti - o, "%s ~n~ ", i ? "~n~" : "");
    int a = off + 1, b = off + per; if (b > g_total) b = g_total;
    if (g_total && o < sizeof ti - 24) snprintf(ti + o, sizeof ti - o, "~n~~n~%d\xe2\x80\x93%d of %d", a, b, g_total);
    phone_text(2, ti); phone_text(3, q ? ar : " "); phone_text(5, w ? rt : " ");
}
static void lib_open(char kind, int idx, const char *name) {   // into an artist / album, or back out
    if (kind == 'r') { g_off_top = g_off[P_BROWSE]; g_in_art = idx; snprintf(g_art_name, sizeof g_art_name, "%s", name); g_off[P_BROWSE] = 0; }
    else if (kind == 'a') {
        if (g_in_art >= 0) g_off_art = g_off[P_BROWSE]; else g_off_top = g_off[P_BROWSE];
        g_in_alb = idx; snprintf(g_alb_name, sizeof g_alb_name, "%s", name); g_off[P_BROWSE] = 0;
    } else if (kind == 'b') {
        if (g_in_alb >= 0) { g_in_alb = -1; g_off[P_BROWSE] = g_in_art >= 0 ? g_off_art : g_off_top; }
        else { g_in_art = -1; g_off[P_BROWSE] = g_off_top; }
    }
    list_refresh(); page_texts();   // (the title: the artist / album)
}
static void page_move(int by) {
    if (g_page != P_BROWSE && g_page != P_UPNEXT && g_page != P_RADIO) return;
    int per = g_page == P_BROWSE && (g_in_alb >= 0 || g_in_art >= 0) ? ROWS - 1 : ROWS;   // (a Back row takes one)
    if (by == ROWS || by == -ROWS) by = by > 0 ? per : -per;
    int off = g_off[g_page] + by;
    if (off > g_total - 1) off = (g_total - 1) / per * per;
    if (off < 0) off = 0;
    g_off[g_page] = off; list_refresh();
}

void app_init(void) {
    snprintf(g_tri_off, sizeof g_tri_off, "%s/triangle-off", phone_dir());
    g_tri = access(g_tri_off, F_OK) != 0; phone_card_hotkey(g_tri);
    snprintf(g_widget_off, sizeof g_widget_off, "%s/widget-off", phone_dir());
    g_widget = access(g_widget_off, F_OK) != 0; phone_card_show(g_widget);
    snprintf(g_light_on, sizeof g_light_on, "%s/light", phone_dir());
    g_light = access(g_light_on, F_OK) == 0; phone_variant(g_light);
}
void app_tick(double t) {
    if (t - g_tnp > 1.0) { g_tnp = t; now_playing(t); speaker_poll(); page_texts(); }
    if (t - g_tlist > 3.0) { g_tlist = t; list_refresh(); }   // the queue moves on as tracks end
    if (g_page == P_SETTINGS) { phone_int(0, g_sync < 0 ? -g_sync : g_sync); phone_int(1, 500); }   // Settings: the delay bar
    else if (g_el >= 0 && g_tot > 0) {      // progress (the meter's Value/Maximum and the m:ss labels bind these)
        double el = g_playing ? t - g_anchor : g_el; if (el < 0) el = 0; if (el > g_tot) el = g_tot;
        phone_int(0, (int32_t)(el * 1000)); phone_int(1, g_tot * 1000);
    }
}
void app_event(int ev) {
    char st[600] = {0}, c[32];
    int left = PHONE_EV_IS_LEFT(ev);
    if (left) ev &= ~PHONE_EV_LEFT;   // Left on a switch row flips it like Right / Cross (value rows: the other way)
    if (ev >= PHONE_EV_PAGE(0) && ev < PHONE_EV_PAGE(8)) {          // a page came on screen: its list in text 2
        g_page = ev - PHONE_EV_PAGE(0); phone_log("page %d", g_page); list_refresh(); page_texts(); return;
    }
    switch (ev) {
    case EV_FF_PLAYPAUSE: case PHONE_EV_CARD_PLAYPAUSE: radio_cmd("status", st, sizeof st);
        radio_cmd(!strncmp(st, "paused", 6) ? "resume" : "pause", NULL, 0); phone_log("play/pause (was: %.60s)", st[0] ? st : "no reply"); break;
    case EV_FF_NEXT: case PHONE_EV_CARD_NEXT: radio_cmd("next", NULL, 0); break;
    case EV_FF_PREV: case PHONE_EV_CARD_PREV: radio_cmd("prev", NULL, 0); break;
    case EV_FF_SHUFFLE: radio_cmd("shuffle", NULL, 0); g_off[P_UPNEXT] = 0; break;
    case EV_FF_DARK:    // light / dark (layout.py's variant 1: light)
        g_light = !g_light; phone_variant(g_light); phone_log("%s mode", g_light ? "light" : "dark");
        if (!g_light) unlink(g_light_on); else { FILE *f = fopen(g_light_on, "w"); if (f) fclose(f); }
        break;
    case EV_FF_TRIANGLE:
        g_tri = !g_tri; phone_card_hotkey(g_tri); phone_log("Triangle %s", g_tri ? "opens FruityMusic" : "off");
        if (g_tri) unlink(g_tri_off); else { FILE *f = fopen(g_tri_off, "w"); if (f) fclose(f); }
        break;
    case EV_FF_WIDGET:
        g_widget = !g_widget; phone_card_show(g_widget); phone_log("home screen widget %s", g_widget ? "shown" : "hidden");
        if (g_widget) unlink(g_widget_off); else { FILE *f = fopen(g_widget_off, "w"); if (f) fclose(f); }
        break;
    case EV_FF_PADCAR: {            // in the car: TV, TV + Controller, Controller (the TV silent); < > step, Cross = >
        static const char *const pc[3] = {"padcar off", "padcar on", "padcar only"};
        g_padcar = (g_padcar + (left ? 2 : 1)) % 3; radio_cmd(pc[g_padcar], NULL, 0); phone_log("%s", pc[g_padcar]); break; }
    case EV_FF_FOOTOUT: {           // on foot: Off, TV, Controller, TV + Controller
        static const char *const fo[4] = {"off", "tv", "pad", "both"};
        int k = !g_foot ? 0 : !strcmp(g_out, "tv") ? 1 : !strcmp(g_out, "pad") ? 2 : 3;
        k = (k + (left ? 3 : 1)) % 4;
        if (!k) radio_cmd("foot off", NULL, 0);
        else { snprintf(c, sizeof c, "footout %s", fo[k]); radio_cmd(c, NULL, 0); if (!g_foot) radio_cmd("foot on", NULL, 0); }
        phone_log("on foot: %s", fo[k]); break; }
    case EV_FF_VOL: {               // on-foot volume: a tap 5 %, held 10 %
        int r = phone_repeat(), step = r < 3 ? 5 : 10;
        g_vol = left ? (g_vol - 1) / step * step : g_vol / step * step + step;
        if (g_vol < 0) g_vol = 0; if (g_vol > 100) g_vol = 100;
        snprintf(c, sizeof c, "footvol %d", g_vol); radio_cmd(c, NULL, 0); page_texts(); return; }
    case EV_FF_SYNC: {              // the controller waits for the TV: + from Off = 10 ms (no jump: easy to hit); a tap
        int r = phone_repeat(), step = r < 3 ? 1 : r < 10 ? 10 : 25, mag = g_sync < 0 ? -g_sync : 0;   // = 1 ms, held = 10 then
        if (!mag) mag = left ? 0 : 10;                                                                  // 25 ms (on round numbers)
        else if (left) mag = (mag + step - 1) / step * step - step;
        else mag = mag / step * step + step;
        g_sync = mag <= 0 ? 0 : mag > 500 ? -500 : -mag; }
        snprintf(c, sizeof c, "sync %d", g_sync); radio_cmd(c, NULL, 0); phone_log("%s", c); break;
    case EV_FF_PAGE: { int r = phone_repeat(); page_move((left ? -1 : 1) * (r < 3 ? ROWS : 100)); return; }   // held: 100 at a time
    case EV_FF_REFRESH:   // Sources' Sign in & manage (the radio's sources page in the PS5 browser, loopback only);
        if (g_page == P_SOURCES) { phone_log("sources page: rc %d", phone_open_url("http://127.0.0.1:9114/")); return; }   // the Library's Refresh
        radio_cmd("reload", NULL, 0); phone_log("refresh: the radio reloads the library"); break;
    default: {
        static const int row_ev[ROWS] = {EV_FF_ROW0, EV_FF_ROW1, EV_FF_ROW2, EV_FF_ROW3, EV_FF_ROW4, EV_FF_ROW5};
        static const int add_ev[ROWS] = {EV_FF_ADD0, EV_FF_ADD1, EV_FF_ADD2, EV_FF_ADD3, EV_FF_ADD4, EV_FF_ADD5};
        if (g_page == P_LIBRARY) {   // Artists / Albums / Songs got the focus (on_focus): Browse opens on that view
            for (int i = 0; i < 3; i++) if (ev == row_ev[i] && (g_view != i || g_in_art >= 0 || g_in_alb >= 0)) {
                g_view = i; g_in_art = g_in_alb = -1; g_off[P_BROWSE] = 0; }
            return;
        }
        for (int i = 0; i < ROWS; i++) {
            if (ev == row_ev[i] && g_kind[i] == 's') {   // Radio: tune the vehicle's radio to it
                char r[64] = "";
                snprintf(c, sizeof c, "tune %d", g_idx[i]); radio_cmd(c, r, sizeof r); phone_log("%s: %s", c, r[0] ? r : "no reply");
                if (strncmp(r, "ok", 2)) {
                    snprintf(g_tune_msg, sizeof g_tune_msg, "%s", !strcmp(r, "err vehicle") ? "Get in a vehicle first" : "Could not tune");
                    g_tune_until = phone_now() + 4; g_tune_idx = g_idx[i];
                } else g_tune_msg[0] = 0;
                break;
            }
            if (ev == row_ev[i] && g_kind[i] == 'S') {   // Sources: on / off, then the library again
                snprintf(c, sizeof c, "%s %s", g_src_on[i] ? "srcoff" : "srcon", g_src_id[i]); radio_cmd(c, st, sizeof st);
                radio_cmd("reload", NULL, 0); phone_log("%s: %s", c, st); break;
            }
            if (ev == row_ev[i] && strchr("bar", g_kind[i]) && g_kind[i]) { lib_open(g_kind[i], g_idx[i], g_name[i]); return; }
            if (ev == row_ev[i] && g_kind[i] == 't') {   // an album's track: the album from there
                snprintf(c, sizeof c, "playalbum %d %d", g_in_alb, g_pos_in[i]); radio_cmd(c, NULL, 0); phone_log("%s", c); break;
            }
            if (ev == add_ev[i] && g_kind[i] == 'a') { snprintf(c, sizeof c, "enqueuealbum %d", g_idx[i]); radio_cmd(c, NULL, 0); phone_log("%s", c); break; }
            if (ev == add_ev[i] && g_kind[i] == 't' && g_idx[i] >= 0) { snprintf(c, sizeof c, "enqueue %d", g_idx[i]); radio_cmd(c, NULL, 0); phone_log("%s", c); break; }
            if (ev == row_ev[i] && g_kind[i]) {        // play it (a queue entry: the ones before it go)
                snprintf(c, sizeof c, g_kind[i] == 'q' ? "playq %d" : "play %d", g_idx[i]); radio_cmd(c, NULL, 0);
                phone_log("%s", c); if (g_page == P_UPNEXT) g_off[P_UPNEXT] = 0; break;
            }
            if (ev == add_ev[i] && g_kind[i] == 'o') { snprintf(c, sizeof c, "enqueue %d", g_idx[i]); radio_cmd(c, NULL, 0); phone_log("%s", c); break; }
        }
    } }
    if (ev == EV_FF_PADCAR || ev == EV_FF_FOOTOUT || ev == EV_FF_SYNC) speaker_poll();
    g_tnp = 0; g_tlist = phone_now() - 2.7;   // now playing right away, the list a moment later (the radio switches tracks)
}
