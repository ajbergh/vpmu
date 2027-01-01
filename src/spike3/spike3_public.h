// license:BSD-3-Clause

#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define S3_WIDTH 1280
#define S3_HEIGHT 720
#define S3_WIDTH2 800
#define S3_HEIGHT2 480
#define S3_RATE 44100

// One machine on PinMAME's emulation thread. All counts are frames or bytes.
void s3_images(const char *directory);
int s3_present(const char *set, const char *root);
// lcd_surface/lcd_stride, when non-null/wide enough, let the primary LCD readback write directly into
// the embedding screen bitmap instead of keeping a private frame buffer.
int s3_start(const char *set, const char *root, const uint8_t *nv, unsigned size, void (*log_line)(const char *),
	uint8_t *lcd_surface, unsigned lcd_stride);
void s3_run(int microseconds);
// The mains fails: the game's power-loss handler commits its settings, audits and high scores to its
// NVRAM files. Runs at most max_ms of emulated time; 1 when the commit happened, 0 when not (or not
// running). Call before s3_save()/s3_stop()
int s3_power_down(int max_ms);
void s3_stop(void);
unsigned s3_save(uint8_t *dst, unsigned capacity);
void s3_io(int (*read_switch)(int), const uint8_t *snapshot, unsigned snapshot_len,
	uint8_t *sol, unsigned nsol, uint8_t *lamp, unsigned nlamp);
// Lamps whose sampled level changed in the last s3_io() tick (manual lamp number, 0..255)
unsigned s3_take_dirty_lamps(uint16_t *ids, uint8_t *values, unsigned capacity);
// A switch edge captured by the driver hook (any host thread); consumed by s3_io
void s3_input_edge(int sw_no, int closed);
void s3_audio(int16_t **channels, int frames);
// The game's memory, for libpinmame's memory maps and PinmameReadMainCPUMemory: the program's variables
// are in this subsystem's memory, not CPU 0's. Returns the bytes copied (size), or 0 when unreadable.
unsigned s3_read_memory(unsigned address, unsigned char *buffer, unsigned size);
// The board's mechanical device status for PinMAME's GetMech
int s3_mech(int mech_no);
// Translating ahead (spike3_cpu.h): the list of translated blocks kept from earlier runs, given before
// s3_start() (NULL or 0 for none), and the list to keep for the next run, the size returned or copied
// into dst when it fits. It holds addresses, lengths, checksums and optional optimized IR blobs
// (no host machine code). 0 when there is none.
void s3_set_blocks(const unsigned char *data, unsigned size);
unsigned s3_blocks(unsigned char *dst, unsigned capacity);
// 1 once the passes that translate most of a given list are over
int s3_blocks_settled(void);
const uint8_t *s3_lcd(unsigned *sequence);
// 1 when the primary LCD was started with an external surface (s3_lcd returns it; no copy into PinMAME's bitmap)
int s3_lcd_direct(void);
// The second physical display (Fallout's 800x480 Playfield LCD); null when the title has none
const uint8_t *s3_lcd1(unsigned *sequence);
// 1 when the secondary LCD readback writes directly into a padded surface (no copy into PinMAME's bitmap)
int s3_lcd1_direct(void);
// Row pitch in bytes of the direct secondary surface
unsigned s3_lcd1_stride(void);
// The profile's declared secondary display: 1 and its size/mirror flag when the title has one, 0 when not
int s3_secondary_display(const char *folder, const char *version, unsigned *width, unsigned *height, int *mirrored);

#ifdef __cplusplus
}
#endif
