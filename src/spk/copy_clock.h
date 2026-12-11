// Keep the game-radio copy at a fixed delay across two audio clocks.
// Copyright (C) 2026 hadobedo. GPL-3.0-or-later (see LICENSE).
#pragma once
#include <stdint.h>

#define COPY_PRIME 4320   // 90 ms, enough to absorb the game's mixer and polling stalls
#define COPY_IN 1000

struct copy_clock {
    double level, step, phase;
    int16_t last[2];
    int started;
};

static inline void copy_clock_reset(struct copy_clock *c) {
    *c = (struct copy_clock){ .level = COPY_PRIME, .step = 1.0 };
}

static inline void copy_clock_level(struct copy_clock *c, unsigned frames) {
    // Sampled at 10 Hz. Filter out mixer bursts, then recover over a few seconds in either direction.
    c->level += (frames - c->level) / 8.0;
    double step = 1.0 + (c->level - COPY_PRIME) / (3 * 48000);
    c->step = step < 0.99 ? 0.99 : step > 1.01 ? 1.01 : step;
}

// At most COPY_IN input frames and 1024 output frames. Carry the fractional position and
// previous sample across TCP packets so a rate change doesn't cut or repeat a whole block.
static inline long copy_clock_pcm(struct copy_clock *c, const int16_t *in, long n, int16_t *out) {
    if (!n) return 0;
    if (!c->started) { c->phase = 1.0; c->started = 1; }
    long count = 0;
    double pos = c->phase;
    for (; pos <= n; pos += c->step) {
        long i = (long)pos;
        const int16_t *a = i ? in + 2 * (i - 1) : c->last;
        const int16_t *b = i < n ? in + 2 * i : a;
        double f = pos - i;
        out[2 * count] = (int16_t)(a[0] + (b[0] - a[0]) * f);
        out[2 * count + 1] = (int16_t)(a[1] + (b[1] - a[1]) * f);
        count++;
    }
    c->last[0] = in[2 * (n - 1)];
    c->last[1] = in[2 * (n - 1) + 1];
    c->phase = pos - n;
    return count;
}
