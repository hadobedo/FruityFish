// proto.h - FruityFish <-> speaker service (service.c), TCP 127.0.0.1:SPK_PORT. Copyright (C) 2026 hadobedo. GPL-3.0-or-later.
// Every message is a spk_hdr; SPK_PCM is followed by len bytes of 48 kHz interleaved stereo int16.
#pragma once
#include <stdint.h>
#define SPK_PORT    9119
#define SPK_VERSION 7
#define SPK_MAGIC   0x4B505346u        // "FSPK"
enum { SPK_HELLO = 1, SPK_ROUTE, SPK_PCM, SPK_FLUSH, SPK_VOL, SPK_QUIT, SPK_SYNC, SPK_STAT, SPK_PADVOL };   // HELLO: service replies u32 version
// SPK_STAT (v6): the service replies u32 = frames buffered (received, not yet played)
// SPK_PADVOL (v7): len = the controller port's own volume 0..32768 (until sent, SPK_VOL's)
enum { SPK_TV = 1, SPK_PAD = 2 };      // SPK_ROUTE: len = mask (0 closes the ports); SPK_VOL: len = 0..32768
// SPK_SYNC (v5): len = (int32) ms. > 0 holds the TV back (the controller lags); < 0 holds the controller back (the TV
// lags, e.g. it sends its sound to Bluetooth speakers), also when the controller plays alone (the car: game on the TV)
struct spk_hdr { uint32_t magic; uint32_t type; uint32_t len; };
