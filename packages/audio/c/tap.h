#ifndef BLOODYTUBE_TAP_H
#define BLOODYTUBE_TAP_H

#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <time.h>

#define BYM_TAP_RATE 48000
#define BYM_TAP_LEN 65536
#define BYM_TAP_STALE_FRAMES BYM_TAP_RATE

static struct {
    pthread_mutex_t mu;
    atomic_int on;
    int64_t put;
    int64_t heard;
    int64_t at_ns;
    float ring[BYM_TAP_LEN];
} g_tap = { .mu = PTHREAD_MUTEX_INITIALIZER };

static int64_t tap_clock_ns(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (int64_t)t.tv_sec * 1000000000 + t.tv_nsec;
}

static void tap_keep(const float *pcm, int32_t frames) {
    if (!atomic_load(&g_tap.on)) return;
    pthread_mutex_lock(&g_tap.mu);
    for (int32_t i = 0; i < frames; i++) {
        g_tap.ring[g_tap.put % BYM_TAP_LEN] = (pcm[i * 2] + pcm[i * 2 + 1]) * 0.5f;
        g_tap.put++;
    }
    pthread_mutex_unlock(&g_tap.mu);
}

static void tap_mark(int64_t waiting_ms) {
    if (!atomic_load(&g_tap.on)) return;
    pthread_mutex_lock(&g_tap.mu);
    g_tap.heard = g_tap.put - waiting_ms * (BYM_TAP_RATE / 1000);
    g_tap.at_ns = tap_clock_ns();
    pthread_mutex_unlock(&g_tap.mu);
}

void bym_listen(int32_t on) {
    pthread_mutex_lock(&g_tap.mu);
    if (atomic_exchange(&g_tap.on, on) != on) {
        g_tap.put = 0;
        g_tap.heard = 0;
        g_tap.at_ns = 0;
    }
    pthread_mutex_unlock(&g_tap.mu);
}

static int64_t tap_end(int32_t frames) {
    int64_t gone = (tap_clock_ns() - g_tap.at_ns) / 1000 * BYM_TAP_RATE / 1000000;
    if (g_tap.at_ns == 0 || gone > BYM_TAP_STALE_FRAMES) return 0;
    int64_t end = g_tap.heard + gone + frames / 2;
    return end > g_tap.put ? g_tap.put : end;
}

int32_t bym_heard(float *out, int32_t frames) {
    pthread_mutex_lock(&g_tap.mu);
    int64_t from = tap_end(frames) - frames;
    int32_t known = from >= 0 && from >= g_tap.put - BYM_TAP_LEN;
    for (int32_t i = 0; known && i < frames; i++) out[i] = g_tap.ring[(from + i) % BYM_TAP_LEN];
    pthread_mutex_unlock(&g_tap.mu);
    return known;
}

#endif
