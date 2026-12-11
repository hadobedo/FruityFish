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
uint64_t game_wheel_station(int idx);
int   game_media(int *media, int *overall);   // Settings > Audio: Media and Overall (0..10); -1 unknown
int   game_radio_duck(float *gain);           // in-world radio ducking, linear 0..1; -1 unavailable
int   game_media_set(int level);           // Media (0..10): the radio everywhere, the TV; 0 ok   // the wheel's station idx (0: none)
int   game_station_name(uint64_t st, char *name, size_t n);
void  game_track_diag(void);
void  game_peek(uint64_t a, int n);
int   game_mute_hook(int on);          // the TV mute hook in (1) / out (0): 0 ok
uint64_t game_mute_list_addr(void);
#define GAME_MUTE_DECODERS 10
int   game_mute_write(const uint64_t *list);   // GAME_MUTE_DECODERS decoder pointers, zero-filled (0 ok)
int   game_station_now(char *station, size_t sn, char *title, size_t tn, char *artist, size_t an, int *el_ms, int *len_ms);
// The Vault's wheel icon: a 256x256 BC7 picture (65,536 bytes, in the texture's tiled block order), NULL = the
// game's own icon again. game_icon_tick (~1 s) keeps ours in place if the game reloads the texture.
void  game_icon_set(const uint8_t *bc7);
void  game_icon_tick(void);
void  game_icon_fallback(const uint8_t *bc7);   // shown for a game station whose own icon is not loaded
int   game_icon_due(void);              // a station icon change waits (apply without the 1 s wait)
void  game_icon_station(uint64_t st);   // pocket radio: show this station's icon in ours (0: ours again)
// Station picker: the wheel's stations (tab-separated names; *cur = tuned index or -1), the count or -1. game_tune
// switches the player's radio (vehicle, or on foot with foot = 1) to wheel station idx: 0 ok. tunediag logs both radios.
int   game_stations(char *out, size_t n, int *cur);
int   game_tune(int idx, int foot);
uint64_t game_car_station(void);   // in a vehicle: the station its radio wants (0: none)
int   game_foot_adopt(void);   // on foot: the game wheel's newer pick taken over as ours (1)
int   game_overall_set(int v);   // the game's Overall level 0..10 (0 ok)
int   game_car_power(int on);   // 0: the vehicle's radio off, and silent (0 ok); 1: given back as the game had it
int   game_prearm(uint64_t st, int veh);   // the radio not in use pre-tuned to st (1 written, 0 already there)
int   game_follow(uint64_t st, int veh);
void  game_icon_stat(void);   // diagnostics: the wheel rows' icons (loaded or not) and our icon requests
int   game_icon_load(void);   // every wheel icon requested (kept in), once per run: 0 done   // getting in / out: the radio you get to plays st (veh: the vehicle's, else on foot)
void  game_tune_diag(void);
extern uint32_t g_donor;       // our station (asset name hash; radio.txt station_hash=, default The Vault)
extern char g_skip[8];          // attach steps left out (radio.txt skip=): b l i m
int   game_foot_radio(int on);       // the game's on-foot (headphones) radio on / off: 0 ok
void  game_foot_mix(int on_foot, uint64_t speaker_station);   // skip the headphone mix for our on-foot playback
void  game_foot_mix_restore(void);   // stock mix again (on stop)
int   game_native(uint64_t fn, int argc, const uint64_t *args, uint64_t ret[3]);   // diagnostic (pedswap): 0 ok
