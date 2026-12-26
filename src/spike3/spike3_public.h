// license:BSD-3-Clause

#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define S3_WIDTH 1280
#define S3_HEIGHT 720
#define S3_RATE 44100

// One machine on PinMAME's emulation thread. All counts are frames or bytes.
void s3_images(const char *directory);
int s3_present(const char *set, const char *root);
int s3_start(const char *set, const char *root, const uint8_t *nv, unsigned size, void (*log_line)(const char *));
void s3_run(int microseconds);
void s3_stop(void);
unsigned s3_save(uint8_t *dst, unsigned capacity);
void s3_io(int (*read_switch)(int), uint8_t *sol, unsigned nsol, uint8_t *lamp, unsigned nlamp);
void s3_audio(int16_t **channels, int frames);
const uint8_t *s3_lcd(unsigned *sequence);

#ifdef __cplusplus
}
#endif
