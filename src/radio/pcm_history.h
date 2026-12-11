// Retain PCM by played/committed byte position across decoder ring wraps.
// Copyright (C) 2026 hadobedo. GPL-3.0-or-later (see LICENSE).
#pragma once
#include <stdint.h>
#include <string.h>

#define RING 30720u
#define HISTORY (2 * RING)

struct pcm_history {
    uint64_t first, end;
    uint8_t pcm[HISTORY];
};

struct pcm_span { uint32_t at, len; };

// Start by muting the whole queued span. After that, only the unplayed part of each commit.
static inline struct pcm_span pcm_mute_span(uint32_t size, uint32_t read, uint32_t write,
                                           uint32_t committed, uint32_t late, int muted) {
    if (!muted) return (struct pcm_span){read, (write + size - read) % size};
    return (struct pcm_span){(write + size - committed + late) % size, committed - late};
}

static inline void pcm_remember(struct pcm_history *h, uint64_t pos, const uint8_t *pcm, uint32_t n) {
    uint32_t at = pos % HISTORY;
    uint32_t a = n < HISTORY - at ? n : HISTORY - at;
    memcpy(h->pcm + at, pcm, a);
    if (n > a) memcpy(h->pcm, pcm + a, n - a);
    if (pos != h->end) h->first = pos;
    h->end = pos + n;
    if (h->end - h->first > HISTORY) h->first = h->end - HISTORY;
}

// A gap in the history must never play bytes left over from an older lap or stream.
static inline uint32_t pcm_recall(const struct pcm_history *h, uint64_t pos, uint8_t *pcm, uint32_t n) {
    uint64_t first = pos > h->first ? pos : h->first;
    uint64_t end = pos + n < h->end ? pos + n : h->end;
    if (first != pos || end != pos + n) memset(pcm, 0, n);
    if (end <= first) return 0;
    pcm += first - pos;
    uint32_t at = first % HISTORY, len = (uint32_t)(end - first);
    uint32_t a = len < HISTORY - at ? len : HISTORY - at;
    memcpy(pcm, h->pcm + at, a);
    if (len > a) memcpy(pcm + a, h->pcm, len - a);
    return len;
}
