#ifndef PASSTHRU_H
#define PASSTHRU_H
#include <stdint.h>
#include <sys/types.h>
// Radio passthrough: play our PCM through GTA VI's own radio stream (GTA6-FM-jellyfin docs/radio-passthrough.md).
// Copyright (C) 2026 hadobedo. GPL-3.0-or-later (see LICENSE).
int  pt_start(pid_t pid, void (*log)(const char *fmt, ...));   // starts the injector thread
void pt_push(const int16_t *pcm, int frames);                  // 48 kHz stereo; caller keeps pt_buffered() < cap
long pt_buffered(void);                                        // frames queued
void pt_watch(int secs);                                       // diagnostics: log the game's playing streams for secs
void pt_mute_list(uint64_t addr);                              // the game's mute list (game_mute_hook), 0: none
void pt_tvmute(int on);                                        // the car: the TV gets silence, the tee (controller) the audio
long pt_read_pos(void);                                        // frames taken so far (monotonic)
void pt_flush(void);                                           // drop queued audio (skip track)
void pt_pause(int on);                                         // paused: the station's own audio plays
int  pt_active(void);                                          // 1 while a target station stream is being fed
void pt_only(uint64_t station);                                // feed only this station (0: whatever is tuned)
// For the speaker service (spk/): 2 = the car's stereo stream is fed, 1 = a parked car's mono stream, 0 = none
int  pt_state(void);
int  pt_ours(void);                                            // 1 while our station is the target (not tuned away)
int  pt_radio_on(void);                                        // the game's radio-active flag (radio +0x1008)
int  pt_in_vehicle(void);                                      // the player is in a vehicle (radio +0x1007 bit 0); headphones play on foot
int  pt_paused(void);
void pt_divert(int on);                                        // on: pt_take() drains the queue, the game gets silence
long pt_take(int16_t *out, long frames);                       // diverted only; frames taken
void pt_tee(int on);                                           // on: keep a copy of what the game is given
long pt_tee_take(int16_t *out, long frames);
long pt_tee_avail(void);                                       // frames in the tee
void pt_tee_keep(long frames);                                 // drop all but the newest `frames`
void pt_dump(void);                                            // log every stream (diagnostics)
int  pt_game_paused(void);                                     // 1 while the game's pause menu is open
int  pt_game_car(void);                                        // 1 while the car plays one of the game's stations (stereo):
                                                               // with the tee on, its PCM is copied (read only)
void pt_pcap(void);   // diagnostics: 10 s of the tee, master alone and mixed
void pt_gain(int q15);   // our PCM scaled (Q15, 32768 = as decoded) before the game gets it
void pt_levels(void);    // logs our / the game stations' RMS and peak since the last call
void pt_autolevel(int on);   // our music levelled to the game stations' loudness (default on)
double pt_autolevel_db(void);
#endif
