#ifndef BLOODYTUBE_STRETCH_H
#define BLOODYTUBE_STRETCH_H

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define BYM_HOP 960
#define BYM_FADE 480
#define BYM_REACH 480
#define BYM_STRIDE 4
#define BYM_STRETCH_ROOM 12288

typedef struct {
    double place;
    int32_t follow;
    int32_t len;
    float out[BYM_HOP * 2];
    float in[BYM_STRETCH_ROOM * 2];
} BymStretch;

static inline int32_t bym_least(int32_t a, int32_t b) { return a < b ? a : b; }

static inline void bym_stretch_forget(BymStretch *s) {
    int32_t gone = bym_least(s->follow, (int32_t)s->place - BYM_REACH);
    if (gone <= 0) return;
    s->len -= gone;
    s->follow -= gone;
    s->place -= gone;
    memmove(s->in, s->in + gone * 2, (size_t)s->len * 2 * sizeof(float));
}

static inline void bym_stretch_feed(BymStretch *s, const float *pcm, int32_t frames) {
    bym_stretch_forget(s);
    int32_t n = bym_least(frames, BYM_STRETCH_ROOM - s->len);
    memcpy(s->in + s->len * 2, pcm, (size_t)n * 2 * sizeof(float));
    s->len += n;
}

static inline int32_t bym_stretch_ready(const BymStretch *s) {
    return (int32_t)s->place + BYM_REACH + BYM_HOP <= s->len && s->follow + BYM_FADE <= s->len;
}

static inline float bym_likeness(const BymStretch *s, int32_t at) {
    const float *a = s->in + s->follow * 2;
    const float *b = s->in + at * 2;
    float same = 0.0f;
    float power = 1e-9f;
    for (int32_t i = 0; i < BYM_FADE * 2; i += 4) {
        same += a[i] * b[i] + a[i + 1] * b[i + 1];
        power += b[i] * b[i] + b[i + 1] * b[i + 1];
    }
    return same * (same < 0 ? -same : same) / power;
}

static inline int32_t bym_best_near(const BymStretch *s, int32_t mid, int32_t reach, int32_t stride) {
    int32_t best = mid;
    float most = bym_likeness(s, mid);
    for (int32_t at = mid > reach ? mid - reach : 0; at <= mid + reach; at += stride) {
        float score = bym_likeness(s, at);
        if (score <= most) continue;
        most = score;
        best = at;
    }
    return best;
}

static inline void bym_stretch_step(BymStretch *s, int32_t speed) {
    int32_t rough = bym_best_near(s, (int32_t)s->place, BYM_REACH - BYM_STRIDE, BYM_STRIDE);
    int32_t from = bym_best_near(s, rough, BYM_STRIDE - 1, 1);
    const float *old = s->in + s->follow * 2;
    const float *new = s->in + from * 2;
    for (int32_t i = 0; i < BYM_FADE * 2; i++) {
        float part = ((float)(i / 2) + 0.5f) / BYM_FADE;
        s->out[i] = old[i] + (new[i] - old[i]) * part;
    }
    memcpy(s->out + BYM_FADE * 2, new + BYM_FADE * 2, (BYM_HOP - BYM_FADE) * 2 * sizeof(float));
    s->follow = from + BYM_HOP;
    s->place += BYM_HOP * speed / 100.0;
}

static inline int32_t bym_stretch_waiting(const BymStretch *s) {
    int32_t left = s ? s->len - (int32_t)s->place : 0;
    return left > 0 ? left : 0;
}

#endif
