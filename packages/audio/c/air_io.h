#ifndef BLOODYTUBE_AIR_IO_H
#define BLOODYTUBE_AIR_IO_H

#include <libavformat/avformat.h>
#include <stdint.h>

typedef struct BymAir BymAir;

int32_t bym_is_air(const char *url);
BymAir *bym_air_open(const char *url, const char *ua, AVIOInterruptCB stop);
int32_t bym_air_next(BymAir *a, AVFormatContext **out_fmt);
void bym_air_free_fmt(AVFormatContext **fmt);
void bym_air_aim(BymAir *a, int64_t ms);
void bym_air_shift(BymAir *a, int64_t pieces);
int64_t bym_air_step_ms(BymAir *a);
int64_t bym_air_length_ms(BymAir *a);
void bym_air_poke(BymAir *a);
void bym_air_close(BymAir *a);

#endif
