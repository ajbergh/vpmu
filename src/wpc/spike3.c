// license:BSD-3-Clause

// Spike 3 extracted-card driver. The CPU adapter uses microseconds so the
// PinMAME scheduler need not count 1.5 billion guest cycles per second.
#include "driver.h"
#include "core.h"
#include "cpuintrf.h"
#include "usrintrf.h"
#include "spike3.h"
#include "../spike3/spike3_public.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

#if HAS_SPIKE3
static UINT8 *nvBlock;
static unsigned nvSize;
static UINT8 sol[CORE_MODOUT_SOL_MAX + 1], lamp[CORE_MODOUT_LAMP_MAX + 1];
static UINT16 dirtyLampId[CORE_MODOUT_LAMP_MAX];
static UINT8 dirtyLampValue[CORE_MODOUT_LAMP_MAX];
static UINT32 lastFrame, lastFrame2;
static int running, lampStateReset;
static int jitOpen; /* the block list is in use and its file left empty (spike3_save_blocks()) */
static void spike3_save_blocks(int empty);
static UINT8 spike3_swSnapshot[CORE_MAXSWCOL];

static int spike3_env_enabled(const char *name)
{
	const char *v = getenv(name);
	return v && *v && v[0] != '0';
}

#ifdef LIBPINMAME
extern void libpinmame_log_info(const char *format, ...);
static void spike3_log(const char *line) { libpinmame_log_info("Spike 3: %s", line); }
#else
static void spike3_log(const char *line) { logerror("Spike 3: %s\n", line); }
#endif
int spike3cpu_ICount;

void spike3cpu_init(void) {}
void spike3cpu_reset(void *param) { (void)param; }
void spike3cpu_exit(void) {}

int spike3cpu_execute(int cycles)
{
	spike3cpu_ICount = cycles;
	if (running) s3_run(cycles);
	if (jitOpen && s3_blocks_settled()) {
		jitOpen = 0;
		spike3_save_blocks(0);
	}
	spike3cpu_ICount = 0;
	return cycles;
}

/* cpuintrf_init_cpu() refuses a CPU without a context, though this one keeps its own */
unsigned spike3cpu_get_context(void *dst) { (void)dst; return sizeof(void *); }
void spike3cpu_set_context(void *src) { (void)src; }
unsigned spike3cpu_get_reg(int regnum) { (void)regnum; return 0; }
void spike3cpu_set_reg(int regnum, unsigned val) { (void)regnum; (void)val; }
void spike3cpu_set_irq_line(int irqline, int state) { (void)irqline; (void)state; }
void spike3cpu_set_irq_callback(int (*callback)(int irqline)) { (void)callback; }

const char *spike3cpu_info(void *context, int regnum)
{
	(void)context;
	switch (regnum) {
	case CPU_INFO_NAME: return "Spike 3";
	case CPU_INFO_FAMILY: return "Cortex-A72 (AArch64) Linux";
	case CPU_INFO_VERSION: return "1.0";
	case CPU_INFO_FILE: return __FILE__;
	case CPU_INFO_CREDITS: return "dynarmic; Linux at the system-call level";
	}
	return "";
}

unsigned spike3cpu_dasm(char *buffer, unsigned pc) { (void)pc; strcpy(buffer, "???"); return 4; }

static MEMORY_READ32_START(spike3_readmem)
	{ 0x00000000, 0x00000003, MRA32_NOP },
MEMORY_END

static MEMORY_WRITE32_START(spike3_writemem)
	{ 0x00000000, 0x00000003, MWA32_NOP },
MEMORY_END
#define SPIKE3_COMPORTS \
	PORT_START /* 2: CORE_COREINPORT */ \
		COREPORT_BITDEF(  0x0001, IPT_COIN1,        IP_KEY_DEFAULT) \
		COREPORT_BITDEF(  0x0002, IPT_COIN2,        IP_KEY_DEFAULT) \
		COREPORT_BITDEF(  0x0004, IPT_COIN3,        KEYCODE_3) \
		COREPORT_BITDEF(  0x0008, IPT_COIN4,        KEYCODE_4) \
		COREPORT_BIT(     0x0010, "Back",           KEYCODE_7) \
		COREPORT_BIT(     0x0020, "Minus",          KEYCODE_8) \
		COREPORT_BIT(     0x0040, "Plus",           KEYCODE_9) \
		COREPORT_BIT(     0x0080, "Select",         KEYCODE_0) \
		COREPORT_BITTOG(  0x0100, "Coin Door",      KEYCODE_END) \
		COREPORT_BITDEF(  0x0200, IPT_START1,       IP_KEY_DEFAULT) \
		COREPORT_BIT(     0x0400, "Tilt",           KEYCODE_INSERT) \
		COREPORT_BIT(     0x0800, "Slam Tilt",      KEYCODE_HOME) \
	PORT_START /* 3: the CPU board's DIP switches (switches 101-108), read through core_getDip(0) */ \
		COREPORT_DIPNAME( 0x0001, 0x0000, "DIP 1") COREPORT_DIPSET(0x0000, DEF_STR(Off)) COREPORT_DIPSET(0x0001, DEF_STR(On)) \
		COREPORT_DIPNAME( 0x0002, 0x0000, "DIP 2") COREPORT_DIPSET(0x0000, DEF_STR(Off)) COREPORT_DIPSET(0x0002, DEF_STR(On)) \
		COREPORT_DIPNAME( 0x0004, 0x0000, "DIP 3") COREPORT_DIPSET(0x0000, DEF_STR(Off)) COREPORT_DIPSET(0x0004, DEF_STR(On)) \
		COREPORT_DIPNAME( 0x0008, 0x0000, "DIP 4") COREPORT_DIPSET(0x0000, DEF_STR(Off)) COREPORT_DIPSET(0x0008, DEF_STR(On)) \
		COREPORT_DIPNAME( 0x0010, 0x0000, "DIP 5") COREPORT_DIPSET(0x0000, DEF_STR(Off)) COREPORT_DIPSET(0x0010, DEF_STR(On)) \
		COREPORT_DIPNAME( 0x0020, 0x0000, "DIP 6") COREPORT_DIPSET(0x0000, DEF_STR(Off)) COREPORT_DIPSET(0x0020, DEF_STR(On)) \
		COREPORT_DIPNAME( 0x0040, 0x0000, "DIP 7") COREPORT_DIPSET(0x0000, DEF_STR(Off)) COREPORT_DIPSET(0x0040, DEF_STR(On)) \
		COREPORT_DIPNAME( 0x0080, 0x0000, "DIP 8") COREPORT_DIPSET(0x0000, DEF_STR(Off)) COREPORT_DIPSET(0x0080, DEF_STR(On))

// Column 11 belongs to the flippers. Exchange those eight matrix entries
// with their manual numbers. The last 23 entries take CPU board switches.
static int exchange(int n)
{
	static const int flip[] = {12, 10, 11, 9, 24, 14, 23, 13};
	int k;
	for (k = 0; k < 8; k++) {
		if (n == flip[k]) return 88 + k;
		if (n == 88 + k) return flip[k];
	}
	return n;
}
static int spike3_sw2m(int n)
{
	if (n >= 0 && n <= 104) return exchange(n);
	if (n >= 1001 && n <= 1020) return n - 896;
	if (n == 1024) return 125;
	if (n == 105) return 126;
	return 127;
}
static int spike3_m2sw(int col, int row)
{
	int n = col * 8 + row;
	return n <= 104 ? exchange(n) : n <= 124 ? n + 896 : n == 125 ? 1024 : n == 126 ? 105 : 106;
}
static int spike3_lamp2m(int n) { return n + 7; }
static int spike3_m2lamp(int col, int row) { return (col - 1) * 8 + row + 1; }

static SWITCH_UPDATE(spike3)
{
	static const int keys[] = {96,97,98,99,1012,1011,1010,1009,1024,93,101,104};
	int i;
	if (!inports) return;
	for (i = 0; i < 12; i++) core_setSw(keys[i], (inports[CORE_COREINPORT] ^ 0x100) & (1 << i));
}

// One atomic-byte snapshot of the switch matrix per I/O tick: s3_io reads one consistent image
// while the host may still be writing the matrix from the table thread.
static void spike3_snapshot_switches(void)
{
	int i;
	for (i = 0; i < CORE_MAXSWCOL; i++) spike3_swSnapshot[i] = coreGlobals.swMatrix[i];
}

static int board_switch(int n)
{
	const int m = spike3_sw2m(n) & 127;
	const int value = (spike3_swSnapshot[m / 8] ^ coreGlobals.invSw[m / 8]) & (1 << (m % 8));
	const int closed = value != 0;
	return n == 11 || n == 12 ? !closed : closed;
}

// Every core_setSw edge from any thread (table/host or emulation): keep the timestamped edge
// for s3_io to replay, so a switch that closes and opens between two ticks still reaches the machine.
static void spike3_swChanged(int m, int closed)
{
	int logical;
	if (m < 0 || m >= CORE_MAXSWCOL * 8) return;
	logical = spike3_m2sw(m / 8, m % 8);
	if (logical == 11 || logical == 12) closed = !closed;
	// Optional trough diagnostics (switches 15-20), enabled with SPIKE3_TROUGH_LOG=1.
	if (logical >= 15 && logical <= 20 && spike3_env_enabled("SPIKE3_TROUGH_LOG")) {
		char text[96];
		snprintf(text, sizeof(text), "trough host edge sw=%d closed=%d", logical, closed ? 1 : 0);
		spike3_log(text);
	}
	s3_input_edge(logical, closed);
}

static void sync_outputs(void)
{
	int i;
	UINT32 bits = 0;
	spike3_snapshot_switches();
	// Sample lamps on every 1 kHz I/O tick too, so fades and writes publish promptly. Only the
	// lamps whose level actually changed are written into PinMAME's outputs below.
	s3_io(board_switch, spike3_swSnapshot, sizeof(spike3_swSnapshot), sol, sizeof(sol), lamp, sizeof(lamp));
	for (i = 1; i <= CORE_MODOUT_SOL_MAX; i++) {
		coreGlobals.physicOutputState[CORE_MODOUT_SOL0 + i - 1].value = sol[i] / 255.0f;
		if (i <= 32 && sol[i]) bits |= CORE_SOLBIT(i);
	}
	coreGlobals.solenoids = coreGlobals.pulsedSolState = bits;
	coreGlobals.solenoids2 &= ~(UINT32)(CORE_LLFLIPSOLBITS | CORE_LRFLIPSOLBITS | 0x10);
	if (sol[48]) coreGlobals.solenoids2 |= CORE_LLFLIPSOLBITS;
	if (sol[46]) coreGlobals.solenoids2 |= CORE_LRFLIPSOLBITS;
	if (sol[33]) coreGlobals.solenoids2 |= 0x10;
	if (lampStateReset) {
		memset((void *)coreGlobals.lampMatrix, 0, sizeof(coreGlobals.lampMatrix));
		for (i = 0; i < CORE_MODOUT_LAMP_MAX; i++) coreGlobals.physicOutputState[CORE_MODOUT_LAMP0 + i].value = 0.f;
		lampStateReset = 0;
	}
	const unsigned dirty = s3_take_dirty_lamps(dirtyLampId, dirtyLampValue, CORE_MODOUT_LAMP_MAX);
	for (i = 0; i < (int)dirty; i++) {
		const unsigned id = dirtyLampId[i];
		if (!id || id > CORE_MODOUT_LAMP_MAX) continue;
		const unsigned index = id - 1;
		const UINT8 value = dirtyLampValue[i];
		coreGlobals.physicOutputState[CORE_MODOUT_LAMP0 + index].value = value / 255.0f;
		if (value) coreGlobals.lampMatrix[index / 8] |= (UINT8)(1u << (index % 8));
		else coreGlobals.lampMatrix[index / 8] &= (UINT8)~(1u << (index % 8));
	}
}
static INTERRUPT_GEN(spike3_io) { if (running) sync_outputs(); }
static INTERRUPT_GEN(spike3_vblank) { core_updateSw(0); if (running) sync_outputs(); }
static int spike3_getSol(int no) { return no >= CORE_FIRSTCUSTSOL && no <= CORE_MODOUT_SOL_MAX ? sol[no] : 0; }
/* The game's memory, for libpinmame's memory maps and PinmameReadMainCPUMemory: the game program's
   variables are in the subsystem's memory, not CPU 0's (core_readMemoryHook) */
static int spike3_readMemory(UINT32 address, UINT8 *buffer, int size)
{
  return size > 0 ? (int)s3_read_memory((unsigned)address, buffer, (unsigned)size) : 0;
}
/* The board's mechanical devices, for PinMAME's GetMech */
static int spike3_getMech(int mechNo) { return mechNo >= 0 ? s3_mech(mechNo) : 0; }

static void spike3_copy_video(struct mame_bitmap *bitmap, const core_tLCDLayout *layout, const UINT8 *pixels, int width, int height)
{
	const int left = layout->left, top = layout->top;
	const int w = bitmap->width - left < width ? bitmap->width - left : width;
	const int h = bitmap->height - top < height ? bitmap->height - top : height;
	int y, x;
	if (w <= 0 || h <= 0) return;
	for (y = 0; y < h; y++) {
		const UINT8 *row = pixels + y * width * 4;
		if (bitmap->depth == 32) memcpy((UINT8 *)bitmap->line[top + y] + left * 4, row, w * 4);
		else for (x = 0; x < w; x++, row += 4)
			((UINT16 *)bitmap->line[top + y])[left + x] = ((row[2] >> 3) << 10) | ((row[1] >> 3) << 5) | (row[0] >> 3);
	}
}
static void spike3_clear_video(struct mame_bitmap *bitmap, const core_tLCDLayout *layout, int width, int height)
{
	const int left = layout->left, top = layout->top;
	const int w = bitmap->width - left < width ? bitmap->width - left : width;
	const int h = bitmap->height - top < height ? bitmap->height - top : height;
	const int bytes = (bitmap->depth + 7) / 8;
	int y;
	if (w <= 0 || h <= 0) return;
	for (y = 0; y < h; y++) memset((UINT8 *)bitmap->line[top + y] + left * bytes, 0, w * bytes);
}
static PINMAME_VIDEO_UPDATE(spike3_lcd_video)
{
	static unsigned debug_calls;
	const unsigned debug_call = ++debug_calls;
	const int trace = spike3_env_enabled("SPIKE3_DISPLAY_TRACE") && (debug_call <= 5 || debug_call % 600 == 0);
	unsigned seq;
	const UINT8 *pixels = s3_lcd(&seq);
	if (trace) {
		char line[192];
		snprintf(line, sizeof(line), "lcd video call=%u seq=%u lastFrame=%u pixels=%d direct=%d",
			debug_call, seq, lastFrame, pixels != NULL, s3_lcd_direct());
		spike3_log(line);
	}
	if (core_video_key(&lastFrame, seq) && CORE_VIDEO_KEEP_UNCHANGED) {
		if (trace) spike3_log("lcd video unchanged return");
		return;
	}
	if (!pixels) {
		if (trace) spike3_log("lcd video no pixels, clearing bitmap");
		fillbitmap(bitmap, 0, NULL);
		return;
	}
	if (s3_lcd_direct()) {
		if (trace) spike3_log("lcd video direct return (HLE wrote bitmap)");
		return;
	}
	if (trace) spike3_log("lcd video copying to PinMAME bitmap");
	spike3_copy_video(bitmap, layout, pixels, S3_WIDTH, S3_HEIGHT);
}
static PINMAME_VIDEO_UPDATE(spike3_lcd2_video)
{
	unsigned seq;
	const UINT8 *pixels = s3_lcd1(&seq);
	if (core_video_key(&lastFrame2, seq) && CORE_VIDEO_KEEP_UNCHANGED) return;
	if (!pixels) { spike3_clear_video(bitmap, layout, layout->length, layout->start); return; }
#ifdef LIBPINMAME
	if (s3_lcd1_direct()) return; // libpinmame's videoFrameSource reads the HLE surface directly
#endif
	spike3_copy_video(bitmap, layout, pixels, layout->length, layout->start);
}
static const UINT32 *spike3_lcd2_source(const core_tLCDLayout *layout, UINT32 *stride_bytes)
{
	unsigned seq;
	const UINT8 *pixels;
	(void)layout;
	if (!s3_lcd1_direct()) return NULL;
	pixels = s3_lcd1(&seq);
	if (!pixels) return NULL;
	*stride_bytes = s3_lcd1_stride();
	return (const UINT32 *)pixels;
}
static core_tLCDLayout spike3_lcd[] = {
	{0, 0, S3_HEIGHT, S3_WIDTH, CORE_VIDEO, (genf *)spike3_lcd_video, NULL}, {0}
};
// Fallout LE/Pro declare a second 800x480 "Playfield LCD" on its own KMS CRTC
static core_tLCDLayout spike3_lcd_dual[] = {
	{0, 0, S3_HEIGHT, S3_WIDTH, CORE_VIDEO, (genf *)spike3_lcd_video, NULL},
	{0, 0, S3_HEIGHT2, S3_WIDTH2, CORE_VIDEO, (genf *)spike3_lcd2_video, NULL}, {0}
};
// A 1280x800 topper-style secondary display (Spike 2's mirrored topper size)
static core_tLCDLayout spike3_lcd_dual_1280x800[] = {
	{0, 0, S3_HEIGHT, S3_WIDTH, CORE_VIDEO, (genf *)spike3_lcd_video, NULL},
	{0, 0, 800, 1280, CORE_VIDEO, (genf *)spike3_lcd2_video, NULL}, {0}
};
static core_tLCDLayout *spike3_secondary_layout(unsigned w, unsigned h)
{
	if (w == S3_WIDTH2 && h == S3_HEIGHT2) return spike3_lcd_dual;
	if (w == 1280 && h == 800) return spike3_lcd_dual_1280x800;
	return NULL;
}

static void spike3_snd_update(int num, INT16 **buffer, int length) { s3_audio(buffer, length); }
static int spike3_sh_start(const struct MachineSound *msound)
{
	const char *names[] = { "Spike 3 Left", "Spike 3 Right" };
	const int vol[] = { MIXER(100, MIXER_PAN_LEFT), MIXER(100, MIXER_PAN_RIGHT) };
	return stream_init_multi(2, names, vol, S3_RATE, 0, spike3_snd_update) < 0;
}
static struct CustomSound_interface spike3_sndInt = { spike3_sh_start, NULL, NULL };

/* The ROM set on PinMAME's ROM path, where PinMAME's loader looks: the folder <set>/,
   else <set>.zip (a self-contained stored zip like Spike 2's) */
static void find_root(const char *name, char *root, int size)
{
	char zip[128];
	int i;
	snprintf(zip, sizeof(zip), "%s.zip", name);
	for (i = 0; i < osd_get_path_count(FILETYPE_ROM); ++i) {
		if (osd_get_path_info(FILETYPE_ROM, i, name) == PATH_IS_DIRECTORY &&
			!osd_get_full_path(FILETYPE_ROM, i, name, root, size)) break;
		if (osd_get_path_info(FILETYPE_ROM, i, zip) == PATH_IS_FILE &&
			!osd_get_full_path(FILETYPE_ROM, i, zip, root, size)) break;
	}
}

int spike3_available(const char *name)
{
	char root[2048] = "";
	find_root(name, root, sizeof(root));
	return s3_present(name, root);
}

static MACHINE_INIT(spike3)
{
	const char *name = Machine->gamedrv->name;
	char root[2048] = "";
	lastFrame = 0;
	lastFrame2 = 0;
	memset(sol, 0, sizeof(sol));
	memset(lamp, 0, sizeof(lamp));
	lampStateReset = 1;
	find_root(name, root, sizeof(root));
	{
		/* the blocks translated in earlier runs, beside the NVRAM as <set>.jit, to translate ahead */
		char jitname[64];
		mame_file *file;
		jitOpen = 0;
		s3_set_blocks(NULL, 0);
		snprintf(jitname, sizeof(jitname), "%s.jit", Machine->gamedrv->name);
		file = mame_fopen(jitname, 0, FILETYPE_NVRAM, 0);
		if (file) {
			const UINT64 size = mame_fsize(file);
			UINT8 *block = size && size < (128u << 20) ? (UINT8 *)malloc((size_t)size) : NULL;
			if (block) {
				s3_set_blocks(block, (unsigned)mame_fread(file, block, (size_t)size));
				jitOpen = 1;
			}
			free(block);
			mame_fclose(file);
		}
	}
	core_setSw(1024, 1);
	coreGlobals.nSolenoids = CORE_MODOUT_SOL_MAX;
	coreGlobals.nLamps = CORE_MODOUT_LAMP_MAX;
	coreGlobals.nGI = 0;
	core_set_pwm_output_driver_value(CORE_MODOUT_LAMP0, coreGlobals.nLamps);
	core_set_pwm_output_driver_value(CORE_MODOUT_SOL0, coreGlobals.nSolenoids);
	// Let the primary LCD readback write straight into PinMAME's 32-bit screen bitmap when it matches
	// the LCD, instead of reading into a private vector and copying the whole frame again here.
	UINT8 *screen = NULL;
	unsigned screen_stride = 0;
	if (Machine->scrbitmap && Machine->scrbitmap->depth == 32 &&
		Machine->scrbitmap->width >= S3_WIDTH && Machine->scrbitmap->height >= S3_HEIGHT) {
		screen = (UINT8 *)Machine->scrbitmap->base;
		screen_stride = (unsigned)Machine->scrbitmap->rowbytes;
	}
	core_screen_direct = screen != NULL ? 1 : 0;
	running = s3_start(name, root, nvBlock, nvSize, spike3_log, screen, screen_stride);
	if (!running) {
		core_screen_direct = 0;
		jitOpen = 0;
		s3_set_blocks(NULL, 0);
		spike3_log("Unable to start extracted Spike 3 image");
	} else {
		/* a list the machine took is kept aside while it is translated ahead (see spike3_save_blocks()) */
		if (jitOpen) {
			jitOpen = s3_blocks(NULL, 0) != 0;
			if (jitOpen) spike3_save_blocks(1);
		}
		core_swEdgeHook = spike3_swChanged;
		core_readMemoryHook = spike3_readMemory;
	}
}

static MACHINE_STOP(spike3)
{
	if (running) {
		/* switched off like the machine: the game commits what it keeps in memory (settings, audits,
		   high scores) to its NVRAM files when the power fails, and only then is the block complete */
		s3_power_down(5000);
		unsigned size = s3_save(NULL, 0);
		UINT8 *data = size ? (UINT8 *)malloc(size) : NULL;
		if (data && s3_save(data, size) == size) {
			free(nvBlock);
			nvBlock = data;
			nvSize = size;
		} else free(data);
		spike3_save_blocks(0);
		core_screen_direct = 0;
		core_swEdgeHook = NULL;
		s3_stop();
		core_readMemoryHook = NULL; /* after the stop: a read meanwhile finds no machine and gets nothing */
		jitOpen = 0;
		running = 0;
	}
}

/* The list of blocks translated in earlier runs (s3_blocks()), beside the NVRAM as <set>.jit. While a list
   read at the start is translated ahead the file is left empty (empty = 1), so that a list which stops the
   machine there is not used again: it is written back once those passes are over, and at the stop. Nothing is
   written when there is no list (translating ahead is off) */
static int spike3_replace_file(const char *from, const char *to)
{
#ifdef _WIN32
	return MoveFileExA(from, to, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) ? 0 : -1;
#else
	return rename(from, to);
#endif
}

static void spike3_save_blocks(int empty)
{
	char name[80], tmpname[88], full[1024], tmpfull[1024];
	mame_file *file;
	const unsigned size = empty ? 0 : s3_blocks(NULL, 0);
	UINT8 *block = size ? (UINT8 *)malloc(size) : NULL;
	if (size && (!block || s3_blocks(block, size) != size)) {
		free(block);
		return;
	}
	snprintf(name, sizeof(name), "%s.jit", Machine->gamedrv->name);
	snprintf(tmpname, sizeof(tmpname), "%s.jit.tmp", Machine->gamedrv->name);
	if (osd_get_full_path(FILETYPE_NVRAM, 0, name, full, sizeof(full)) ||
		osd_get_full_path(FILETYPE_NVRAM, 0, tmpname, tmpfull, sizeof(tmpfull))) {
		free(block);
		return;
	}
	file = mame_fopen(tmpname, 0, FILETYPE_NVRAM, 1);
	if (file) {
		const UINT32 wrote = size ? mame_fwrite(file, block, size) : 0;
		mame_fclose(file);
		if (wrote == size) {
			if (spike3_replace_file(tmpfull, full) != 0) remove(tmpfull);
		} else remove(tmpfull);
	}
	free(block);
}

static NVRAM_HANDLER(spike3)
{
	if (read_or_write) {
		if (file && nvBlock && nvSize) mame_fwrite(file, nvBlock, nvSize);
		return;
	}
	free(nvBlock);
	nvBlock = NULL;
	nvSize = 0;
	if (file) {
		const UINT64 size = mame_fsize(file);
		if (size && size < (64u << 20) && (nvBlock = (UINT8 *)malloc((size_t)size)) != NULL)
			nvSize = mame_fread(file, nvBlock, (size_t)size);
	}
}

MACHINE_DRIVER_START(spike3)
	MDRV_IMPORT_FROM(PinMAME)
	MDRV_CORE_INIT_RESET_STOP(spike3, NULL, spike3)
	MDRV_CPU_ADD_TAG("mcpu", SPIKE3, 1000000)
	MDRV_CPU_MEMORY(spike3_readmem, spike3_writemem)
	MDRV_CPU_VBLANK_INT(spike3_vblank, 1)
	MDRV_CPU_PERIODIC_INT(spike3_io, 1000)
	MDRV_NVRAM_HANDLER(spike3)
	MDRV_SWITCH_UPDATE(spike3)
	MDRV_SWITCH_CONV(spike3_sw2m, spike3_m2sw)
	MDRV_LAMP_CONV(spike3_lamp2m, spike3_m2lamp)
	MDRV_SOUND_ADD(CUSTOM, spike3_sndInt)
	MDRV_SOUND_ATTRIBUTES(SOUND_SUPPORTS_STEREO)
	MDRV_SCREEN_SIZE(S3_WIDTH, S3_HEIGHT)
	MDRV_VISIBLE_AREA(0, S3_WIDTH - 1, 0, S3_HEIGHT - 1)
	MDRV_VIDEO_ATTRIBUTES(VIDEO_TYPE_RASTER | VIDEO_RGB_DIRECT | VIDEO_NEEDS_6BITS_PER_GUN) /* 32-bit colour, as the display's */
MACHINE_DRIVER_END

static core_tGameData spike3Data = {
	GEN_SPIKE3, spike3_lcd,
	{ FLIP_SW(FLIP_L) | FLIP_SOL(FLIP_L), 4, CORE_MAXLAMPCOL - CORE_CUSTLAMPCOL,
		CORE_MODOUT_SOL_MAX - CORE_FIRSTCUSTSOL + 1, 0, 0, 0, 0, spike3_getSol, NULL, spike3_getMech }
};

#define S3_SET(id, title, stem, folder, version, hash, large) \
	INPUT_PORTS_START(id) CORE_PORTS SPIKE3_COMPORTS INPUT_PORTS_END \
	static void init_##id(void) { \
		unsigned sw = 0, sh = 0; int sm = 0; \
		core_tLCDLayout *dual = NULL; \
		if (s3_secondary_display(folder, version, &sw, &sh, &sm)) \
			dual = spike3_secondary_layout(sw, sh); \
		if (dual) { \
			spike3Data.lcdLayout = dual; \
			dual[1].videoFrameSource = (genf *)spike3_lcd2_source; \
		} else { \
			spike3Data.lcdLayout = spike3_lcd; \
		} \
		core_gameData = &spike3Data; } \
	ROM_START(id) ROM_REGION(4, REGION_USER1, ROMREGION_ERASE00) ROM_END \
	CORE_GAMEDEFNV(id, title " (" version ", Spike 3 experimental)", 2026, "Stern", spike3, GAME_NOT_WORKING)
#include "../spike3/spike3_sets.inc"
#undef S3_SET
#endif
