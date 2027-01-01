// license:BSD-3-Clause

// PinMAME Spike 3 subsystem - the LCD: the game's GBM, EGL and OpenGL ES, drawn by the host
//
// The game links Mesa's libgbm, libEGL and libGLESv2, which need the Raspberry Pi's GPU driver. The host
// stands in for the three (spike3_hle's stand-in libraries, put where the card keeps Mesa's, /usr/lib64) and
// draws with ANGLE - OpenGL ES on Direct3D 11 - loaded at run time from a directory the host names:
//
//  - GBM is bookkeeping: a buffer object is a size, a stride, a format, and a KMS "dumb" buffer of the
//    machine's own display model (spike3_drm) behind it, so the handle the game gives drmModeAddFB is real;
//  - EGL is one display, one config (XRGB8888, as the game's KMS framebuffers are), contexts that share
//    their textures and, per guest thread, the binding the game made current;
//  - a buffer object the game imports as an EGLImage (eglCreateImageKHR, then glEGLImageTargetTexture2DOES)
//    is a texture here, which the game draws into through a framebuffer object;
//  - the game does not swap: it flips. drmModePageFlip (through the card's own libdrm, to spike3_drm's
//    ioctl) names a framebuffer, and what that buffer's texture holds is the frame, read back through pixel
//    buffers and handed to display_config::on_frame; the flip's completion comes at the next 60 Hz vertical
//    blank, which is what paces the game's render thread.
//
// The game's calls go to ANGLE as they are: object names are ANGLE's, handed to the game as they come, and
// pointers into guest memory are host pointers into the guest's address space (one block of host memory).
// With no ANGLE the same libraries are there and nothing is drawn.

#pragma once

#include "spike3_drm.h"
#include "spike3_hle.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <vector>

class spike3_video_frames;

class spike3_gl
{
public:
	// The LCD: what the game draws, and when the host wants it
	struct display_config
	{
		std::string gl_dir;   // a directory with ANGLE's libEGL and libGLESv2; empty: nothing is drawn
		uint32_t lcd_width = 1920, lcd_height = 1080; // the LCD's size, which lcd_storage is of
		// Asked at each frame the game shows (its number, from 1): whether the host wants its pixels
		std::function<bool (uint64_t frame, uint64_t now_ns)> want_frame;
		// The frame: RGBA, top row first (b,g,r,x bytes with bgra: little endian 0x00RRGGBB words)
		std::function<void (const uint8_t *pixels, uint32_t width, uint32_t height, uint64_t frame, uint64_t now_ns)> on_frame;
		// Optional storage owned by the embedding machine, of the frame's size, which a frame is read into
		// where it can be: it must stay writable at a stable address until emulation stops. lcd_stride is
		// the row pitch in bytes (0 for tightly packed width * 4); a larger pitch lets the readback write
		// straight into a host bitmap with row padding.
		std::span<uint8_t> lcd_storage;
		uint32_t lcd_stride = 0;
		// Fallout's declared second display (800x480 "Playfield LCD", its own KMS CRTC/framebuffer):
		// the secondary frame is read back into secondary_lcd_storage and/or on_secondary_frame.
		// secondary_lcd_stride is its row pitch in bytes (0 for tightly packed width * 4).
		uint32_t secondary_lcd_width = 0, secondary_lcd_height = 0;
		// true: the secondary frame is horizontally mirrored (left/right swapped), for a topper display
		// viewed through a mirror as Spike 2's spike2_lcd_topper does
		bool secondary_mirrored = false;
		std::span<uint8_t> secondary_lcd_storage;
		uint32_t secondary_lcd_stride = 0;
		std::function<void (const uint8_t *pixels, uint32_t width, uint32_t height, uint64_t frame, uint64_t now_ns)> on_secondary_frame;
		bool bgra = false;
		void *native_window = nullptr; // standalone EGL presentation, bypass CPU readback
		int window_width = 0, window_height = 0;
		// The decoded video clips' pictures: an EGLImage of a dma-buf that is one of these (not a GBM
		// buffer object) is uploaded from its pixels (spike3_hle_video.h)
		spike3_video_frames *video_frames = nullptr;
	};

	explicit spike3_gl(spike3_drm &drm);
	~spike3_gl();
	spike3_gl(const spike3_gl &) = delete;
	spike3_gl &operator=(const spike3_gl &) = delete;

	// Opens ANGLE when the display names it. `log` gets what the host says; false: no ANGLE, nothing is drawn
	// (the stand-in libraries are there all the same)
	bool start(const display_config &cfg, std::function<void (const std::string &)> log);
	// The stand-in libraries, for spike3_linux::config::stand_ins
	std::vector<spike3_hle::stand_in> libraries();
	bool drawing() const;
	uint64_t delivered() const; // successful swaps or frame callbacks
	uint64_t frames() const;   // pictures the game has flipped to the panel

	struct impl;
private:
	std::unique_ptr<impl> m_impl;
};
