// spk.h - FruityFish's side of the speaker service (see spk.c). Copyright (C) 2026 hadobedo. GPL-3.0-or-later.
#pragma once
// At start, before the game is touched: connects to the service, loading it into SceShellUI if it isn't there.
int  spk_prepare(void (*log)(const char *fmt, ...));
int  spk_start(void (*log)(const char *fmt, ...));   // after pt_start
void spk_stop(void);
void spk_flush(void);                                // a skip: the service drops what it has buffered                                 // routes off; the service stays in ShellUI, idle
// foot: play on foot through the service; out: SPK_TV | SPK_PAD (proto.h); pad_car: controller copy in the car;
// vol: 0..100 for the service's ports; sync_ms: Bluetooth compensation (> 0 holds the TV back, < 0 the controller)
void spk_set(int foot, int out, int pad_car, int vol, int sync_ms);
void spk_carlead(int ms);
void spk_ourlead(int ms);   // added to car_lead while the car plays our station (ours lands later on the controller)   // in the car the controller waits max(0, ms - sync_ms) (default 0: the same sync as on foot)
int  spk_connected(void);
void spk_capture(void);   // diagnostics: 20 s of the car copy to /data/fruityfish/carcopy.wav
int  spk_mode(void);       // 0 the game's radio only, 1 on foot (the service plays ours), 2 in the car (the controller's copy)
