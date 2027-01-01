#define _POSIX_C_SOURCE 200809L

#include "air_io.h"
#include "deadline.h"

#include <inttypes.h>
#include <libavutil/error.h>
#include <libavutil/mem.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define BYM_AIR_MARK "#air="
#define BYM_AIR_URL_CAP 4096
#define BYM_AIR_ASK_CAP 4160
#define BYM_AIR_UA_CAP 512
#define BYM_AIR_ROOM 4
#define BYM_AIR_HOLD_MS 5000
#define BYM_AIR_IO_BUF 32768
#define BYM_AIR_PIECE_FIRST 131072
#define BYM_AIR_PIECE_MOST 8388608
#define BYM_AIR_SILENCE_US 15000000
#define BYM_AIR_GIVE_UP_MS 45000
#define BYM_AIR_RETRY_MS 250
#define BYM_AIR_BACKOFF_STEPS 4
#define BYM_AIR_WAIT_MS 100

typedef struct {
    uint8_t *data;
    int64_t len;
    int64_t pos;
} Piece;

struct BymAir {
    char url[BYM_AIR_URL_CAP];
    char ua[BYM_AIR_UA_CAP];
    AVIOInterruptCB stop;
    pthread_mutex_t mu;
    pthread_cond_t cv;
    Piece *ready[BYM_AIR_ROOM];
    int32_t count;
    int64_t piece;
    int64_t at_ms;
    int64_t step_ms;
    int64_t last;
    int64_t want;
    int32_t status;
    int32_t running;
    int32_t orphan;
    atomic_int quit;
    atomic_int epoch;
};

typedef struct {
    BymAir *air;
    int64_t want;
    int32_t epoch;
    int32_t failures;
    int64_t lost_ms;
} Hunt;

int32_t bym_is_air(const char *url) {
    return url && strstr(url, BYM_AIR_MARK) != NULL;
}

static void free_piece(Piece *p) {
    if (!p) return;
    free(p->data);
    free(p);
}

static int is_stale(void *opaque) {
    Hunt *h = (Hunt *)opaque;
    return atomic_load(&h->air->quit) || atomic_load(&h->air->epoch) != h->epoch;
}

static int32_t make_room(Piece *p, int64_t *cap) {
    if (p->len < *cap) return 0;
    if (*cap >= BYM_AIR_PIECE_MOST) return AVERROR(EFBIG);
    uint8_t *more = (uint8_t *)realloc(p->data, (size_t)*cap * 2);
    if (!more) return AVERROR(ENOMEM);
    p->data = more;
    *cap *= 2;
    return 0;
}

static int32_t read_whole(AVIOContext *io, Piece *p) {
    int64_t cap = BYM_AIR_PIECE_FIRST;
    p->data = (uint8_t *)malloc((size_t)cap);
    if (!p->data) return AVERROR(ENOMEM);
    int rc = 0;
    while ((rc = make_room(p, &cap)) == 0) {
        int n = avio_read(io, p->data + p->len, (int)(cap - p->len));
        if (n <= 0) return n == AVERROR_EOF || n == 0 ? 0 : n;
        p->len += n;
    }
    return rc;
}

static int32_t fetch_piece(Hunt *h, Piece *p) {
    char url[BYM_AIR_ASK_CAP];
    snprintf(url, sizeof(url), "%s&sq=%" PRId64, h->air->url, h->want);
    AVDictionary *opts = NULL;
    av_dict_set(&opts, "icy", "0", 0);
    av_dict_set(&opts, "seekable", "0", 0);
    av_dict_set_int(&opts, "rw_timeout", BYM_AIR_SILENCE_US, 0);
    if (h->air->ua[0]) av_dict_set(&opts, "user_agent", h->air->ua, 0);
    AVIOContext *io = NULL;
    AVIOInterruptCB stale = { is_stale, h };
    int rc = avio_open2(&io, url, AVIO_FLAG_READ, &stale, &opts);
    av_dict_free(&opts);
    if (rc < 0) return rc;
    rc = read_whole(io, p);
    avio_closep(&io);
    if (rc < 0) return rc;
    return p->len > 0 ? 0 : AVERROR(EAGAIN);
}

static int32_t keep_piece(Hunt *h, Piece *p) {
    BymAir *a = h->air;
    pthread_mutex_lock(&a->mu);
    int32_t kept = !is_stale(h);
    if (kept) {
        a->ready[a->count++] = p;
        a->want = h->want + 1;
        h->failures = 0;
        h->lost_ms = 0;
        pthread_cond_broadcast(&a->cv);
    }
    pthread_mutex_unlock(&a->mu);
    return kept;
}

static int64_t back_off(Hunt *h) {
    int32_t step = h->failures < BYM_AIR_BACKOFF_STEPS ? h->failures : BYM_AIR_BACKOFF_STEPS;
    int64_t ms = (int64_t)BYM_AIR_RETRY_MS << step;
    struct timespec at = bym_deadline(ms);
    while (!is_stale(h) && pthread_cond_timedwait(&h->air->cv, &h->air->mu, &at) == 0) {}
    h->failures += 1;
    return ms;
}

static void miss_piece(Hunt *h, int32_t rc, int64_t took_ms) {
    BymAir *a = h->air;
    pthread_mutex_lock(&a->mu);
    if (!is_stale(h)) {
        h->lost_ms += took_ms + back_off(h);
        int32_t over = rc == AVERROR_HTTP_FORBIDDEN || h->lost_ms >= BYM_AIR_GIVE_UP_MS;
        if (over && !is_stale(h)) a->status = rc;
        pthread_cond_broadcast(&a->cv);
    }
    pthread_mutex_unlock(&a->mu);
}

static int32_t is_past_end(BymAir *a) {
    return a->last >= 0 && a->want > a->last;
}

static int32_t is_idle(BymAir *a) {
    return is_past_end(a) || a->status != 0 || a->count >= BYM_AIR_ROOM;
}

static int32_t wait_for_room(Hunt *h) {
    BymAir *a = h->air;
    pthread_mutex_lock(&a->mu);
    while (!is_stale(h) && is_idle(a)) pthread_cond_wait(&a->cv, &a->mu);
    if (is_stale(h)) {
        h->failures = 0;
        h->lost_ms = 0;
    }
    h->epoch = atomic_load(&a->epoch);
    h->want = a->want;
    pthread_mutex_unlock(&a->mu);
    return !atomic_load(&a->quit);
}

static int64_t now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static void hunt_once(Hunt *h) {
    Piece *p = (Piece *)calloc(1, sizeof(Piece));
    int64_t since = now_ms();
    int32_t rc = p ? fetch_piece(h, p) : AVERROR(ENOMEM);
    if (rc == 0 && keep_piece(h, p)) return;
    free_piece(p);
    if (rc != 0) miss_piece(h, rc, now_ms() - since);
}

static void drop_ready(BymAir *a) {
    for (int32_t i = 0; i < a->count; i++) free_piece(a->ready[i]);
    a->count = 0;
}

static void free_air(BymAir *a) {
    drop_ready(a);
    pthread_cond_destroy(&a->cv);
    pthread_mutex_destroy(&a->mu);
    free(a);
}

static void *hunt_main(void *arg) {
    Hunt h = { .air = (BymAir *)arg };
    BymAir *a = h.air;
    while (wait_for_room(&h)) hunt_once(&h);
    pthread_mutex_lock(&a->mu);
    a->running = 0;
    int32_t orphan = a->orphan;
    pthread_mutex_unlock(&a->mu);
    if (orphan) free_air(a);
    return NULL;
}

static int32_t read_mark(BymAir *a, const char *url) {
    const char *mark = strstr(url, BYM_AIR_MARK);
    if (!mark || mark - url >= BYM_AIR_URL_CAP) return -1;
    memcpy(a->url, url, (size_t)(mark - url));
    int32_t over = 0;
    int n = sscanf(mark, BYM_AIR_MARK "%" SCNd64 ",%" SCNd64 ",%" SCNd64 ",%" SCNd32, &a->piece, &a->at_ms, &a->step_ms, &over);
    a->last = over ? a->piece : -1;
    return n >= 3 && a->step_ms > 0 ? 0 : -1;
}

static int32_t start_hunt(BymAir *a) {
    pthread_t thread;
    a->running = 1;
    if (pthread_create(&thread, NULL, hunt_main, a) == 0) return pthread_detach(thread);
    a->running = 0;
    return -1;
}

static int64_t piece_at(BymAir *a, int64_t ms) {
    int64_t off = ms - a->at_ms;
    int64_t pieces = off >= 0 ? off / a->step_ms : -((a->step_ms - 1 - off) / a->step_ms);
    return a->piece + pieces > 0 ? a->piece + pieces : 0;
}

static int64_t first_piece(BymAir *a) {
    if (a->last >= 0) return 0;
    return piece_at(a, a->at_ms - (a->step_ms > BYM_AIR_HOLD_MS ? a->step_ms : BYM_AIR_HOLD_MS));
}

BymAir *bym_air_open(const char *url, const char *ua, AVIOInterruptCB stop) {
    BymAir *a = (BymAir *)calloc(1, sizeof(BymAir));
    if (!a) return NULL;
    pthread_mutex_init(&a->mu, NULL);
    pthread_cond_init(&a->cv, NULL);
    a->stop = stop;
    if (ua) snprintf(a->ua, sizeof(a->ua), "%s", ua);
    if (read_mark(a, url) == 0) {
        a->want = first_piece(a);
        if (start_hunt(a) == 0) return a;
    }
    free_air(a);
    return NULL;
}

static int read_cb(void *opaque, uint8_t *buf, int size) {
    Piece *p = (Piece *)opaque;
    int64_t left = p->len - p->pos;
    int n = left < size ? (int)left : size;
    if (n <= 0) return AVERROR_EOF;
    memcpy(buf, p->data + p->pos, (size_t)n);
    p->pos += n;
    return n;
}

static int64_t seek_cb(void *opaque, int64_t off, int whence) {
    Piece *p = (Piece *)opaque;
    if (whence == AVSEEK_SIZE) return p->len;
    int64_t from = whence == SEEK_CUR ? p->pos : whence == SEEK_END ? p->len : 0;
    if (from + off < 0 || from + off > p->len) return -1;
    p->pos = from + off;
    return p->pos;
}

static AVIOContext *wrap_piece(Piece *p) {
    uint8_t *buf = (uint8_t *)av_malloc(BYM_AIR_IO_BUF);
    AVIOContext *io = buf ? avio_alloc_context(buf, BYM_AIR_IO_BUF, 0, p, read_cb, NULL, seek_cb) : NULL;
    if (!io) av_free(buf);
    return io;
}

static void free_io(AVIOContext *io) {
    if (!io) return;
    free_piece((Piece *)io->opaque);
    av_freep(&io->buffer);
    avio_context_free(&io);
}

void bym_air_free_fmt(AVFormatContext **fmt) {
    if (!*fmt) return;
    AVIOContext *io = (*fmt)->pb;
    avformat_close_input(fmt);
    free_io(io);
}

static int32_t open_piece(Piece *p, AVFormatContext **out_fmt) {
    AVIOContext *io = wrap_piece(p);
    AVFormatContext *fmt = io ? avformat_alloc_context() : NULL;
    if (!fmt) {
        if (io) free_io(io);
        else free_piece(p);
        return AVERROR(ENOMEM);
    }
    fmt->pb = io;
    fmt->flags |= AVFMT_FLAG_CUSTOM_IO;
    int rc = avformat_open_input(&fmt, NULL, av_find_input_format("mov"), NULL);
    if (rc < 0) free_io(io);
    else *out_fmt = fmt;
    return rc;
}

static int32_t is_stopped(BymAir *a) {
    return a->stop.callback && a->stop.callback(a->stop.opaque);
}

static Piece *take_ready(BymAir *a) {
    if (a->count == 0) return NULL;
    Piece *p = a->ready[0];
    a->count -= 1;
    memmove(a->ready, a->ready + 1, sizeof(a->ready[0]) * (size_t)a->count);
    pthread_cond_broadcast(&a->cv);
    return p;
}

static void await_piece(BymAir *a) {
    while (a->count == 0 && a->status == 0 && !is_past_end(a) && !is_stopped(a)) {
        struct timespec at = bym_deadline(BYM_AIR_WAIT_MS);
        pthread_cond_timedwait(&a->cv, &a->mu, &at);
    }
}

int32_t bym_air_next(BymAir *a, AVFormatContext **out_fmt) {
    pthread_mutex_lock(&a->mu);
    await_piece(a);
    Piece *p = is_stopped(a) ? NULL : take_ready(a);
    int32_t status = is_past_end(a) ? AVERROR_EOF : a->status;
    pthread_mutex_unlock(&a->mu);
    if (p) return open_piece(p, out_fmt);
    return status != 0 && !is_stopped(a) ? status : AVERROR_EXIT;
}

static void move_to(BymAir *a, int64_t piece) {
    drop_ready(a);
    a->want = piece > 0 ? piece : 0;
    if (is_past_end(a)) a->want = a->last;
    a->status = 0;
    atomic_fetch_add(&a->epoch, 1);
    pthread_cond_broadcast(&a->cv);
}

void bym_air_aim(BymAir *a, int64_t ms) {
    pthread_mutex_lock(&a->mu);
    move_to(a, piece_at(a, ms));
    pthread_mutex_unlock(&a->mu);
}

void bym_air_shift(BymAir *a, int64_t pieces) {
    pthread_mutex_lock(&a->mu);
    move_to(a, a->want - a->count - 1 + pieces);
    pthread_mutex_unlock(&a->mu);
}

int64_t bym_air_step_ms(BymAir *a) {
    return a->step_ms;
}

int64_t bym_air_length_ms(BymAir *a) {
    return a->last >= 0 ? a->at_ms + a->step_ms : 0;
}

void bym_air_poke(BymAir *a) {
    if (!a) return;
    pthread_mutex_lock(&a->mu);
    pthread_cond_broadcast(&a->cv);
    pthread_mutex_unlock(&a->mu);
}

void bym_air_close(BymAir *a) {
    if (!a) return;
    pthread_mutex_lock(&a->mu);
    atomic_store(&a->quit, 1);
    pthread_cond_broadcast(&a->cv);
    a->orphan = a->running;
    int32_t stopped = !a->running;
    pthread_mutex_unlock(&a->mu);
    if (stopped) free_air(a);
}
