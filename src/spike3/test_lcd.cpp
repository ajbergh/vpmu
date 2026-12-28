// license:BSD-3-Clause
// Standalone: build the spike3_test_lcd CMake target (or link like spike3boot).
// Checks that a scaled BGRA readback writes the expected pixels at the right row offsets when the
// destination surface has PinMAME's padded row stride.
#include "spike3_gl_impl.h"
#include "spike3_drm.h"
#include "spike3_memory.h"

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

int main()
{
	const char *gl_dir = std::getenv("SPIKE3_ANGLE");
	if (!gl_dir || !*gl_dir) gl_dir = std::getenv("SPIKE2_ANGLE");
	if (!gl_dir || !*gl_dir) {
		std::fprintf(stderr, "spike3_test_lcd: set SPIKE3_ANGLE to the ANGLE libEGL/libGLESv2 directory\n");
		return 1;
	}

	spike3_memory mem;
	if (!mem.ok()) { std::fprintf(stderr, "spike3_test_lcd: guest memory reservation failed\n"); return 1; }
	spike3_drm drm(mem);
	drm.start(64, 48, 60);

	// The source KMS buffer is larger than the LCD target: the readback must use its scaled FBO path.
	constexpr uint32_t src_w = 64, src_h = 48;
	constexpr uint32_t dst_w = 32, dst_h = 24;
	// PinMAME's 32-bit screen bitmap rounds its row width up by eight pixels of safety padding.
	constexpr uint32_t stride = (dst_w + 8) * 4;
	constexpr uint8_t sentinel = 0xA5;

	spike3_gl::impl gl(drm);
	gl.cfg.gl_dir = gl_dir;
	gl.cfg.bgra = true;
	gl.cfg.lcd_width = dst_w;
	gl.cfg.lcd_height = dst_h;
	gl.cfg.lcd_stride = stride;
	std::vector<uint8_t> storage(size_t(stride) * dst_h, sentinel);
	gl.cfg.lcd_storage = storage;
	bool delivered = false;
	gl.cfg.on_frame = [&](const uint8_t *, uint32_t w, uint32_t h, uint64_t, uint64_t) {
		delivered = (w == dst_w && h == dst_h);
	};
	std::string lines;
	gl.log_fn = [&](const std::string &line) { lines += line; lines += '\n'; };
	std::string error;
	if (!spike3_glhost::open_host(gl.api, gl.cfg.gl_dir, error)) {
		std::fprintf(stderr, "spike3_test_lcd: %s\n", error.c_str());
		return 1;
	}
	gl.host_libs = true;
	if (!gl.start_host_loaded()) {
		std::fprintf(stderr, "spike3_test_lcd: ANGLE context start failed:\n%s", lines.c_str());
		return 1;
	}
	gl.make_current(1);
	const char *extensions = reinterpret_cast<const char *>(gl.api.glGetString(spike3_glhost::GL_EXTENSIONS));
	if (!extensions || !std::strstr(extensions, "GL_EXT_read_format_bgra")) {
		std::fprintf(stderr, "spike3_test_lcd: host GL lacks GL_EXT_read_format_bgra:\n%s", extensions ? extensions : "(null)");
		return 1;
	}

	constexpr spike3_glhost::GLenum GL_TEXTURE_MIN_FILTER = 0x2801, GL_TEXTURE_MAG_FILTER = 0x2800;
	constexpr spike3_glhost::GLint GL_LINEAR = 0x2601;
	// Four solid quadrants: scaling each by 2x2 samples only within one quadrant, so the expected
	// output pixels are exact. Distinct R and B values catch a mistaken RGBA/BGRA byte order.
	const uint8_t colors[4][3] = { // R, G, B for top-left, top-right, bottom-left, bottom-right
		{ 0xE0, 0x20, 0x40 },
		{ 0x20, 0xE0, 0x40 },
		{ 0x20, 0x40, 0xE0 },
		{ 0xF0, 0xE0, 0x10 },
	};
	std::vector<uint8_t> source(size_t(src_w) * src_h * 4);
	for (uint32_t y = 0; y < src_h; y++) {
		for (uint32_t x = 0; x < src_w; x++) {
			const int quadrant = (y >= src_h / 2 ? 2 : 0) + (x >= src_w / 2 ? 1 : 0);
			uint8_t *p = &source[(size_t(y) * src_w + x) * 4];
			p[0] = colors[quadrant][0];
			p[1] = colors[quadrant][1];
			p[2] = colors[quadrant][2];
			p[3] = 0xFF;
		}
	}

	spike3_glhost::GLuint texture = 0;
	gl.api.glGenTextures(1, &texture);
	gl.api.glBindTexture(spike3_glhost::GL_TEXTURE_2D, texture);
	gl.api.glTexParameteri(spike3_glhost::GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
	gl.api.glTexParameteri(spike3_glhost::GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
	gl.api.glTexImage2D(spike3_glhost::GL_TEXTURE_2D, 0, spike3_glhost::GL_RGBA, src_w, src_h, 0,
		spike3_glhost::GL_RGBA, spike3_glhost::GL_UNSIGNED_BYTE, source.data());

	spike3_gl::impl::buffer_object bo;
	bo.width = src_w;
	bo.height = src_h;
	bo.texture = texture;
	// The readback ring keeps the GPU work behind fences: issue frames until an earlier PBO is ready.
	for (int i = 0; i < 500 && !delivered; i++) {
		gl.read_frame(bo, false, uint64_t(i) * 1000000);
		if (!delivered) std::this_thread::sleep_for(std::chrono::milliseconds(1));
	}
	if (!delivered) {
		std::fprintf(stderr, "spike3_test_lcd: no frame was delivered\n%s", lines.c_str());
		return 1;
	}

	int failures = 0;
	auto fail = [&](const char *why, uint32_t x, uint32_t y) {
		if (failures++ < 8) std::fprintf(stderr, "spike3_test_lcd: %s at (%u,%u)\n", why, x, y);
	};
	for (uint32_t y = 0; y < dst_h; y++) {
		const uint8_t *row = &storage[size_t(y) * stride];
		for (uint32_t x = 0; x < dst_w; x++) {
			const int quadrant = (y >= dst_h / 2 ? 2 : 0) + (x >= dst_w / 2 ? 1 : 0);
			const uint8_t *p = row + size_t(x) * 4;
			// BGRA bytes of the quadrant's colour, followed by the source's opaque alpha.
			if (p[0] != colors[quadrant][2] || p[1] != colors[quadrant][1] || p[2] != colors[quadrant][0]) {
				fail("wrong BGRA pixel", x, y);
				if (failures >= 8) break;
			} else if (p[3] != 0xFF) {
				fail("wrong alpha byte", x, y);
				if (failures >= 8) break;
			}
		}
		for (uint32_t i = dst_w * 4; i < stride; i++)
			if (row[i] != sentinel) fail("row padding was overwritten", i / 4, y);
	}
	if (failures) {
		std::fprintf(stderr, "spike3_test_lcd: %d check(s) failed\n", failures);
		return 1;
	}

	gl.api.glDeleteTextures(1, &texture);
	if (gl.display && gl.api.eglMakeCurrent) gl.api.eglMakeCurrent(gl.display, nullptr, nullptr, nullptr);
	for (const auto &item : gl.contexts)
		if (item.second) gl.api.eglDestroyContext(gl.display, item.second);
	if (gl.pbuffer) gl.api.eglDestroySurface(gl.display, gl.pbuffer);
	return 0;
}
