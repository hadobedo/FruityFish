// game.h - what FruityFish reads and writes in GTA VI (PPSA38500 v01.002.001). Data, plus one code cave (song line).
// Copyright (C) 2026 hadobedo. GPL-3.0-or-later (see LICENSE).
#pragma once
#include <stdint.h>
#include <sys/types.h>

typedef void (*game_log_fn)(const char *fmt, ...);

int   game_attach(game_log_fn log);   // finds the game process: 0 ok, -1 not running
pid_t game_pid(void);
int   game_alive(void);               // 1 while the attached process is still the game
double game_age(void);              // seconds since the game started (-1 unknown)
int   game_radio_ready(void);         // 1 once the radio object and its station list exist
// The Vault (a hidden station the game streams normally) on the radio wheel: our station. Returns its station
// pointer, 0 on failure. Safe to call again (e.g. after the game rebuilt its list).
uint64_t game_station_setup(void);
// Our station's wheel label (and its name everywhere): UTF-8, the game's ~n~ line breaks and ~INPUT_..~ glyphs,
// up to 191 bytes (cut on a UTF-8 and ~token~ boundary). Written when it changes; kept by game_live_tick.
void  game_station_label(const char *text);
// ~50 ms: keeps the label, and rebuilds the open wheel's label after a change (live label).
void  game_live_tick(void);
// Radio wheel open with our station tuned or highlighted: 1 = next (R2), -1 = previous (L2), 2 = shuffle (L3),
// 0 = nothing. Poll ~50 ms.
int   game_wheel_pad(void);
// The game's own station name and song line again (on stop).
void  game_station_restore(void);
uint64_t game_tuned(void);
int   game_station_name(uint64_t st, char *name, size_t n);
void  game_track_diag(void);
void  game_peek(uint64_t a, int n);
int   game_mute_hook(int on);          // the TV mute hook in (1) / out (0): 0 ok
uint64_t game_mute_list_addr(void);
int   game_mute_write(const uint64_t *list);   // the 16 decoders muted (0 ok)   // its list (16 decoder pointers), 0 while out
int   game_station_now(char *station, size_t sn, char *title, size_t tn, char *artist, size_t an, int *el_ms, int *len_ms);
// The Vault's wheel icon: a 256x256 BC7 picture (65,536 bytes, in the texture's tiled block order), NULL = the
// game's own icon again. game_icon_tick (~1 s) keeps ours in place if the game reloads the texture.
void  game_icon_set(const uint8_t *bc7);
void  game_icon_tick(void);
void  game_icon_station(uint64_t st);   // pocket radio: show this station's icon in ours (0: ours again)
// Station picker: the wheel's stations (tab-separated names; *cur = tuned index or -1), the count or -1. game_tune
// switches the player's radio (vehicle, or on foot with foot = 1) to wheel station idx: 0 ok. tunediag logs both radios.
int   game_stations(char *out, size_t n, int *cur);
int   game_tune(int idx, int foot);
void  game_tune_diag(void);
extern char g_skip[8];          // attach steps left out (radio.txt skip=): b l i m
int   game_foot_radio(int on);       // the game's on-foot (headphones) radio on / off: 0 ok
int   game_native(uint64_t fn, int argc, const uint64_t *args, uint64_t ret[3]);   // diagnostic (pedswap): 0 ok
