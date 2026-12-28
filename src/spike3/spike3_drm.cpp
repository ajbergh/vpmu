// license:BSD-3-Clause

// PinMAME Spike 3 subsystem - a 64-bit game's display. See spike3_drm.h

#include "spike3_drm.h"
#include "../wpc/core_rgb_cxx.h"

#include <algorithm>
#include <cstdio>
#include <cstring>

namespace {
constexpr int64_t E_NOENT = 2, E_NOMEM = 12, E_FAULT = 14, E_INVAL = 22, E_NOTTY = 25;
constexpr unsigned OFFSET_SHIFT = 28;                       // MAP_DUMB's offset: the handle up there

void put16(uint8_t *p, uint32_t v) { const uint16_t x = uint16_t(v); std::memcpy(p, &x, 2); }
void put32(uint8_t *p, uint32_t v) { std::memcpy(p, &v, 4); }
uint32_t get32(const uint8_t *p) { uint32_t v; std::memcpy(&v, p, 4); return v; }
uint64_t get64(const uint8_t *p) { uint64_t v; std::memcpy(&v, p, 8); return v; }
}

void spike3_drm::start(uint32_t width, uint32_t height, uint32_t hz,
	uint32_t secondary_width, uint32_t secondary_height)
{
	const std::lock_guard<std::mutex> lock(m_lock);
	m_width = width;
	m_height = height;
	m_secondary_width = secondary_width;
	m_secondary_height = secondary_height;
	m_hz = hz;
	m_buffers.clear();
	m_framebuffers.clear();
	m_next_handle = 1;
	m_next_fb = 100;
	m_on_screen.clear();
	m_shown = 0;
	m_copy.clear();
	m_copy_of = buffer();
	m_flips.clear();
}

spike3_drm::dumb spike3_drm::create_dumb(uint32_t width, uint32_t height, uint32_t bpp)
{
	dumb out;
	buffer b;
	b.width = width; b.height = height; b.bpp = bpp;
	if (!b.width || !b.height || b.width > 7680 || b.height > 7680 || (b.bpp != 16 && b.bpp != 32)) return out;
	b.pitch = (b.width * b.bpp / 8 + 63) & ~63u;
	b.size = (uint64_t(b.pitch) * b.height + spike3_memory::PAGE_SIZE - 1) & ~(spike3_memory::PAGE_SIZE - 1);
	b.addr = m_mem.map(0, b.size, spike3_memory::PROT_READ | spike3_memory::PROT_WRITE);
	if (!b.addr) return out;
	const uint32_t handle = m_next_handle++;
	m_buffers[handle] = b;
	out.handle = handle; out.pitch = b.pitch; out.addr = b.addr; out.size = b.size;
	return out;
}

void spike3_drm::destroy_dumb(uint32_t handle)
{
	auto it = m_buffers.find(handle);
	if (it == m_buffers.end()) return;
	m_mem.unmap(it->second.addr, it->second.size);
	m_buffers.erase(it);
}

uint32_t spike3_drm::handle_of_framebuffer(uint32_t fb) const
{
	const auto it = m_framebuffers.find(fb);
	return it == m_framebuffers.end() ? 0 : it->second;
}

bool spike3_drm::readable(uint64_t now_ns) const
{
	return !m_flips.empty() && m_flips.front().due_ns <= now_ns;
}

uint64_t spike3_drm::next_readable_ns(uint64_t now_ns) const
{
	return !m_flips.empty() && m_flips.front().due_ns > now_ns ? m_flips.front().due_ns : 0;
}

// A page flip's completion: struct drm_event_vblank { u32 type, length; u64 user_data; u32 tv_sec, tv_usec,
// sequence, crtc_id }, DRM_EVENT_FLIP_COMPLETE (2), stamped with the time of the vertical blank
int64_t spike3_drm::read(uint8_t *dst, uint64_t len, uint64_t now_ns)
{
	if (len < 32) return -E_INVAL; // smaller than one drm_event_vblank
	uint64_t n = 0;
	while (!m_flips.empty() && m_flips.front().due_ns <= now_ns && n + 32 <= len) {
		const flip f = m_flips.front();
		m_flips.pop_front();
		uint8_t e[32] = {};
		put32(e, 2); put32(e + 4, 32);
		std::memcpy(e + 8, &f.user_data, 8);
		put32(e + 16, uint32_t(f.due_ns / 1000000000ull)); put32(e + 20, uint32_t(f.due_ns % 1000000000ull / 1000));
		put32(e + 24, uint32_t(f.due_ns / (1000000000ull / m_hz))); put32(e + 28, f.crtc);
		std::memcpy(dst + n, e, 32);
		n += 32;
	}
	return int64_t(n);
}

// struct drm_mode_modeinfo, with blanking intervals a panel of the size could have
void spike3_drm::mode(uint8_t out[68], uint32_t width, uint32_t height) const
{
	std::memset(out, 0, 68);
	const uint32_t htotal = width + 160, vtotal = height + 30;
	put32(out + 0, htotal * vtotal / 1000 * m_hz);
	put16(out + 4, width); put16(out + 6, width + 48); put16(out + 8, width + 80); put16(out + 10, htotal);
	put16(out + 14, height); put16(out + 16, height + 3); put16(out + 18, height + 13); put16(out + 20, vtotal);
	put32(out + 24, m_hz);
	put32(out + 32, 0x48); // preferred, from the driver
	std::snprintf(reinterpret_cast<char *>(out + 36), 32, "%ux%u", width, height);
}

int64_t spike3_drm::ioctl(uint32_t req, uint64_t arg, uint64_t now_ns, std::string &note)
{
	if (((req >> 8) & 0xff) != 0x64) return -E_NOTTY; // 'd'
	const uint32_t size = (req >> 16) & 0x3fff;
	uint8_t s[128] = {};
	if (size > sizeof(s) || (size && !m_mem.read(arg, s, size))) return -E_FAULT;
	auto done = [&]() { return m_mem.write(arg, s, size) ? int64_t(0) : -E_FAULT; };
	// an object list the caller gives room for: filled when it holds them all (n ids from `first`)
	auto ids = [&](size_t pointer, size_t count, uint32_t first, uint32_t n = 1) {
		if (get64(s + pointer) && get32(s + count) >= n)
			for (uint32_t i = 0; i < n; i++) m_mem.put<uint32_t>(get64(s + pointer) + 4ull * i, first + i);
		put32(s + count, n);
	};
	switch (req & 0xff) {
	case 0x0c: { // GET_CAP { u64 capability, value }: dumb buffers, and nothing more
		const uint64_t v = get64(s) == 1 ? 1 : 0;
		std::memcpy(s + 8, &v, 8);
		return done();
	}
	case 0xa0: { // GETRESOURCES: four id lists, their counts, the size limits
		put32(s + 32, 0);
		const uint32_t crtcs = has_secondary() ? 2u : 1u;
		if (get64(s + 8) && get32(s + 36) >= 1) m_mem.put<uint32_t>(get64(s + 8), CRTC_PRIMARY);
		if (has_secondary() && get64(s + 8) && get32(s + 36) >= 2) m_mem.put<uint32_t>(get64(s + 8) + 4, CRTC_SECONDARY);
		put32(s + 36, crtcs);
		ids(16, 40, CONNECTOR, OUTPUTS); ids(24, 44, ENCODER, OUTPUTS);
		put32(s + 48, 0); put32(s + 52, 7680); put32(s + 56, 0); put32(s + 60, 7680);
		return done();
	}
	case 0xa1: { // GETCRTC { u64 connectors; u32 count, crtc, fb, x, y, gamma, mode_valid; modeinfo }
		const uint32_t crtc = get32(s + 12);
		if (crtc != CRTC_PRIMARY && !(has_secondary() && crtc == CRTC_SECONDARY)) return -E_NOENT;
		const bool secondary = crtc == CRTC_SECONDARY;
		const uint32_t w = secondary ? m_secondary_width : m_width, h = secondary ? m_secondary_height : m_height;
		put32(s + 16, m_on_screen[crtc]); put32(s + 20, 0); put32(s + 24, 0); put32(s + 28, 256); put32(s + 32, 1);
		mode(s + 36, w, h);
		return done();
	}
	case 0xa2: { // SETCRTC, the same
		const uint32_t crtc = get32(s + 12);
		if (crtc != CRTC_PRIMARY && !(has_secondary() && crtc == CRTC_SECONDARY)) return -E_NOENT;
		const uint32_t fb = get32(s + 16);
		if (fb && !m_framebuffers.count(fb)) return -E_NOENT;
		m_on_screen[crtc] = fb;
		if (fb) {
			if (crtc == CRTC_PRIMARY) { m_shown++; copy_shown(); }
			if (m_on_show) m_on_show(crtc, fb, false, now_ns);
		}
		return done();
	}
	case 0xb0: { // PAGE_FLIP { u32 crtc_id, fb_id, flags, reserved; u64 user_data }: the framebuffer is shown now, and
		// with DRM_MODE_PAGE_FLIP_EVENT (1) its completion comes at the next vertical blank, after the last owed
		const uint32_t crtc = get32(s);
		if (crtc != CRTC_PRIMARY && !(has_secondary() && crtc == CRTC_SECONDARY)) return -E_NOENT;
		const uint32_t fb = get32(s + 4), flags = get32(s + 8);
		if (!m_framebuffers.count(fb)) return -E_NOENT;
		if (flags & 1) {
			const uint64_t vblank = 1000000000ull / m_hz;
			const uint64_t after = m_flips.empty() ? now_ns : std::max(now_ns, m_flips.back().due_ns);
			flip f;
			f.due_ns = (after / vblank + 1) * vblank;
			f.user_data = get64(s + 16);
			f.crtc = crtc;
			m_flips.push_back(f);
		}
		m_on_screen[crtc] = fb;
		if (crtc == CRTC_PRIMARY) { m_shown++; copy_shown(); }
		if (m_on_show) m_on_show(crtc, fb, true, now_ns);
		return 0;
	}
	case 0xa6: { // GETENCODER { u32 encoder, type, crtc, possible_crtcs, possible_clones }
		const uint32_t encoder = get32(s);
		if (encoder < ENCODER || encoder >= ENCODER + OUTPUTS) return -E_NOENT;
		const bool secondary = has_secondary() && encoder == ENCODER + 1;
		put32(s + 4, 2); // TMDS
		put32(s + 8, secondary ? CRTC_SECONDARY : CRTC_PRIMARY);
		put32(s + 12, secondary ? 2u : 1u); // bit 0 = CRTC_PRIMARY, bit 1 = CRTC_SECONDARY
		put32(s + 16, 0);
		return done();
	}
	case 0xa7: { // GETCONNECTOR { u64 encoders, modes, props, values; u32 modes, props, encoders, encoder, connector, type, type id, ... }
		const uint32_t index = get32(s + 48) - CONNECTOR;
		if (index >= OUTPUTS) return -E_NOENT;
		const bool dual = has_secondary();
		const bool secondary = dual && index == 0; // connector A carries the second screen, B the backbox LCD
		const uint32_t w = secondary ? m_secondary_width : m_width;
		const uint32_t h = secondary ? m_secondary_height : m_height;
		const uint32_t encoder = dual ? (secondary ? ENCODER + 1 : ENCODER) : ENCODER + index;
		if (get64(s + 8) && get32(s + 32) >= 1) {
			uint8_t m[68];
			mode(m, w, h);
			if (!m_mem.write(get64(s + 8), m, sizeof(m))) return -E_FAULT;
		}
		put32(s + 32, 1);
		put32(s + 36, 0);
		if (get64(s) && get32(s + 40) >= 1) m_mem.put<uint32_t>(get64(s), encoder);
		put32(s + 40, 1);
		put32(s + 44, encoder);
		put32(s + 52, 11); put32(s + 56, index + 1); put32(s + 60, 1); // HDMI-A-1 and HDMI-A-2, both connected
		put32(s + 64, secondary ? 154u : dual ? 477u : 480u);
		put32(s + 68, secondary ? 86u : dual ? 268u : 111u);
		put32(s + 72, 1);      // mm; the subpixel order unknown
		return done();
	}
	case 0xae: { // ADDFB { u32 fb, width, height, pitch, bpp, depth, handle }
		const uint32_t handle = get32(s + 24);
		if (!m_buffers.count(handle)) return -E_NOENT;
		const uint32_t fb = m_next_fb++;
		m_framebuffers[fb] = handle;
		put32(s, fb);
		return done();
	}
	case 0xaf: // RMFB
		if (!m_framebuffers.erase(get32(s))) return -E_NOENT;
		for (auto &crtc : m_on_screen) if (crtc.second == get32(s)) crtc.second = 0;
		return 0;
	case 0xb2: { // CREATE_DUMB { u32 height, width, bpp, flags, handle, pitch; u64 size }
		const uint32_t height = get32(s), width = get32(s + 4), bpp = get32(s + 8);
		if (!width || !height || width > 7680 || height > 7680 || (bpp != 16 && bpp != 32)) return -E_INVAL;
		const dumb d = create_dumb(width, height, bpp);
		if (!d.handle) return -E_NOMEM;
		put32(s + 16, d.handle); put32(s + 20, d.pitch);
		std::memcpy(s + 24, &d.size, 8);
		note = "display buffer " + std::to_string(d.handle) + ": " + std::to_string(width) + " x " + std::to_string(height) + ", " + std::to_string(bpp) + " bits";
		return done();
	}
	case 0xb3: { // MAP_DUMB { u32 handle, pad; u64 offset }
		if (!m_buffers.count(get32(s))) return -E_NOENT;
		const uint64_t offset = uint64_t(get32(s)) << OFFSET_SHIFT;
		std::memcpy(s + 8, &offset, 8);
		return done();
	}
	case 0xb4: { // DESTROY_DUMB
		auto it = m_buffers.find(get32(s));
		if (it == m_buffers.end()) return -E_NOENT;
		m_mem.unmap(it->second.addr, it->second.size);
		m_buffers.erase(it);
		return 0;
	}
	default:
		return -E_NOTTY;
	}
}

uint64_t spike3_drm::memory(uint64_t offset, uint64_t len) const
{
	const auto it = m_buffers.find(uint32_t(offset >> OFFSET_SHIFT));
	return it != m_buffers.end() && len <= it->second.size ? it->second.addr : 0;
}

void spike3_drm::copy_shown()
{
	const std::lock_guard<std::mutex> lock(m_lock);
	if (!m_wanted) return;
	const auto screen = m_on_screen.find(CRTC_PRIMARY);
	const auto fb = screen == m_on_screen.end() ? m_framebuffers.end() : m_framebuffers.find(screen->second);
	const auto b = fb == m_framebuffers.end() ? m_buffers.end() : m_buffers.find(fb->second);
	if (b == m_buffers.end()) return;
	m_copy_of = b->second;
	m_copy.resize(size_t(b->second.pitch) * b->second.height);
	if (!m_mem.read(b->second.addr, m_copy.data(), m_copy.size())) m_copy.clear();
}

bool spike3_drm::frame(std::vector<uint8_t> &bgra, uint32_t &w, uint32_t &h)
{
	const std::lock_guard<std::mutex> lock(m_lock);
	m_wanted = true;
	if (m_copy.empty()) return false;
	w = m_copy_of.width;
	h = m_copy_of.height;
	bgra.resize(size_t(w) * h * 4);
	for (uint32_t y = 0; y < h; y++) {
		const uint8_t *src = &m_copy[size_t(y) * m_copy_of.pitch];
		uint8_t *dst = &bgra[size_t(y) * w * 4];
		if (m_copy_of.bpp != 16) std::memcpy(dst, src, size_t(w) * 4); // XRGB8888: b,g,r,x bytes already
		else core_rgb565_to_xrgb(reinterpret_cast<UINT32 *>(dst), reinterpret_cast<const UINT16 *>(src), int(w), 255); // RGB565 (SIMD)
	}
	return true;
}
