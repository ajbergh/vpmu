// license:BSD-3-Clause

// PinMAME Spike 3 subsystem - a 64-bit game's display: /dev/dri/card*, at the kernel's interface
//
// The game's libdrm (the machine's own) sends its requests (linux/uapi/drm) here as ioctls: one connected
// connector with one mode, one encoder, one CRTC, and "dumb" buffers. The game renders with the GPU into
// buffers its GBM objects made (the host's, spike3_hle_gl: a GBM buffer is a dumb buffer made here) and
// shows one by PAGE_FLIP, which names a framebuffer; with DRM_MODE_PAGE_FLIP_EVENT the kernel sends a
// completion event, a 32-byte drm_event_vblank the game reads from the device (drmHandleEvent) at the next
// vertical blank, 60 times a second - what paces its render thread. SETCRTC shows a buffer at once.
// (The 32-bit games' is in cgc_devices.)

#pragma once

#include "spike3_memory.h"

#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <vector>

class spike3_drm
{
public:
	// Guest-visible KMS object ids. The primary CRTC scans out the backbox LCD on connector B
	// (ENCODER_COUNT=2 connectors: 33 = A, 34 = B). A title with a declared second display
	// (Fallout's 800x480 Playfield LCD) adds CRTC_SECONDARY; connector A then advertises that mode
	// on encoder ENCODER+1, while connector B stays primary on ENCODER.
	static constexpr uint32_t CRTC_PRIMARY = 50, CRTC_SECONDARY = 51;
	static constexpr uint32_t ENCODER = 40;
	static constexpr uint32_t CONNECTOR = 33, OUTPUTS = 2;

	explicit spike3_drm(spike3_memory &mem) : m_mem(mem) {}

	// `secondary_width`/`secondary_height` 0: the single mirrored 1080p topology of the cabinet.
	void start(uint32_t width, uint32_t height, uint32_t hz,
		uint32_t secondary_width = 0, uint32_t secondary_height = 0);
	bool has_secondary() const { return m_secondary_width && m_secondary_height; }

	// -errno or the result; -25 (ENOTTY) for a request it does not model
	int64_t ioctl(uint32_t req, uint64_t arg, uint64_t now_ns, std::string &note);
	// mmap() of the device at the offset MAP_DUMB gave: where the buffer is
	uint64_t memory(uint64_t offset, uint64_t len) const;

	// A page flip's completion events: read() gives the whole events that are due (0 when none is yet, a
	// blocking read then waits), readable() says whether one is
	int64_t read(uint8_t *dst, uint64_t len, uint64_t now_ns);
	bool readable(uint64_t now_ns) const;
	uint64_t next_readable_ns(uint64_t now_ns) const;

	// A dumb buffer made for the host (a GBM buffer): its handle, with where it is in guest memory and its pitch;
	// 0 when there is no room
	struct dumb { uint32_t handle = 0, pitch = 0; uint64_t addr = 0, size = 0; };
	dumb create_dumb(uint32_t width, uint32_t height, uint32_t bpp);
	void destroy_dumb(uint32_t handle);
	// The buffer handle a framebuffer shows (0 when there is none)
	uint32_t handle_of_framebuffer(uint32_t fb) const;
	// Called when the game flips (PAGE_FLIP) or sets the CRTC: the framebuffer it shows and when
	using shown_fn = std::function<void (uint32_t crtc, uint32_t fb, bool page_flip, uint64_t now_ns)>;
	void on_show(shown_fn f) { m_on_show = std::move(f); }
	uint32_t width() const { return m_width; }
	uint32_t height() const { return m_height; }
	uint32_t secondary_width() const { return m_secondary_width; }
	uint32_t secondary_height() const { return m_secondary_height; }

	// The picture on the panel, as it was when it went up, as b,g,r,x bytes (little endian 0x00RRGGBB words,
	// the fourth byte unused); false before the first one. From any thread. The shown buffer is copied only
	// while someone asks for pictures
	bool frame(std::vector<uint8_t> &bgra, uint32_t &w, uint32_t &h);
	uint64_t shown() const { return m_shown; }  // pictures shown so far

private:
	struct buffer { uint32_t width = 0, height = 0, bpp = 0, pitch = 0; uint64_t size = 0, addr = 0; };

	spike3_memory &m_mem;
	uint32_t m_width = 0, m_height = 0, m_secondary_width = 0, m_secondary_height = 0, m_hz = 60;
	std::map<uint32_t, buffer> m_buffers;         // by handle
	std::map<uint32_t, uint32_t> m_framebuffers;  // framebuffer id -> handle
	std::map<uint32_t, uint32_t> m_on_screen;     // CRTC id -> framebuffer id
	uint32_t m_next_handle = 1, m_next_fb = 100;
	uint64_t m_shown = 0;
	std::mutex m_lock;                            // the picture's copy against a reader on another thread
	bool m_wanted = false;
	buffer m_copy_of;
	std::vector<uint8_t> m_copy;
	struct flip { uint64_t due_ns = 0, user_data = 0; uint32_t crtc = 0; };
	std::deque<flip> m_flips;                     // events owed, in order
	shown_fn m_on_show;

	void mode(uint8_t out[68], uint32_t width, uint32_t height) const;
	void copy_shown();
};
