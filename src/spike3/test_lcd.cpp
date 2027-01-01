// license:BSD-3-Clause
// Standalone: build the spike3_test_lcd CMake target (or link like spike3boot).
// Checks that scaled BGRA readback writes the expected pixels at the right row offsets when the
// destination surfaces (primary and Fallout's secondary display) have padded row strides.
#include "spike3_gl_impl.h"
#include "spike3_paths.h"
#include "spike3_profiles.h"
#include "spike3_public.h"
#include "spike3_png.h"
#include "spike3_drm.h"
#include "spike3_memory.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>
#include <filesystem>
#include <vector>

namespace {

int check_paths()
{
	int failures = 0;
	auto fail = [&](const char *why) {
		std::fprintf(stderr, "spike3_test_lcd: path check failed: %s\n", why);
		failures++;
	};
	const std::string unicode = "Spike 3 Pok\xc3\xa9mon \xe6\x97\xa5\xe6\x9c\xac\xe8\xaa\x9e";
	if (spike3_paths::to_utf8(spike3_paths::from_utf8(unicode)) != unicode) fail("UTF-8 path conversion round-trip");
#if defined(_WIN32)
	const std::wstring expected = L"Spike 3 Pok\u00e9mon \u65e5\u672c\u8a9e";
	if (spike3_paths::widen(unicode) != expected) fail("UTF-8 to UTF-16 conversion");
	if (spike3_paths::narrow(expected) != unicode) fail("UTF-16 to UTF-8 conversion");
	const wchar_t *env_name = L"SPIKE3_TEST_PATH_UTF8";
	const std::wstring env_value = L"D:\\Spike \u00e9 \u65e5\u672c";
	SetEnvironmentVariableW(env_name, env_value.c_str());
	if (spike3_paths::from_environment("SPIKE3_TEST_PATH_UTF8") != spike3_paths::narrow(env_value))
		fail("environment variable UTF-8 conversion");
	SetEnvironmentVariableW(env_name, nullptr);
#endif
	std::error_code ec;
	const std::filesystem::path dir = std::filesystem::temp_directory_path(ec);
	if (ec) { fail("temp directory path"); return failures; }
	const std::string file_name = "spike3_test_\xc3\xa9\xe6\x97\xa5.bin";
	const std::filesystem::path file_path = dir / spike3_paths::from_utf8(file_name);
	const std::string file_utf8 = spike3_paths::to_utf8(file_path);
	const char payload[] = "spike3 utf8 path test";
	bool wrote = false, read_ok = false;
	if (std::FILE *f = spike3_paths::open(file_utf8, "wb")) {
		wrote = std::fwrite(payload, 1, sizeof(payload), f) == sizeof(payload);
		std::fclose(f);
	}
	if (wrote) {
		if (std::FILE *f = spike3_paths::open(file_utf8, "rb")) {
			char buf[sizeof(payload)] = {};
			read_ok = std::fread(buf, 1, sizeof(buf), f) == sizeof(buf) && std::memcmp(buf, payload, sizeof(payload)) == 0;
			std::fclose(f);
		}
	}
	std::filesystem::remove(file_path, ec);
	if (!wrote) fail("open non-ASCII file for writing");
	else if (!read_ok) fail("read back non-ASCII file");
	// spike3_write_png must use the same UTF-8 path handling
	const std::filesystem::path png_path = dir / spike3_paths::from_utf8("spike3_test_\xc3\xa9\xe6\x97\xa5.png");
	const uint8_t rgba[4 * 2 * 2] = { 0x10, 0x20, 0x30, 0xFF, 0x40, 0x50, 0x60, 0xFF,
		0x70, 0x80, 0x90, 0xFF, 0xA0, 0xB0, 0xC0, 0xFF };
	bool png_wrote = spike3_write_png(spike3_paths::to_utf8(png_path), rgba, 2, 2);
	bool png_read = false;
	if (png_wrote) {
		if (std::FILE *f = spike3_paths::open(spike3_paths::to_utf8(png_path), "rb")) {
			uint8_t sig[8] = {};
			png_read = std::fread(sig, 1, sizeof(sig), f) == sizeof(sig) && sig[0] == 0x89 && sig[1] == 'P' && sig[2] == 'N' && sig[3] == 'G';
			std::fclose(f);
		}
	}
	std::filesystem::remove(png_path, ec);
	if (!png_wrote) fail("write PNG to non-ASCII path");
	else if (!png_read) fail("read back PNG at non-ASCII path");
	return failures;
}

int check_gl_lifecycle(const char *gl_dir, spike3_drm &drm)
{
	int failures = 0;
	auto fail = [&](const char *why) {
		std::fprintf(stderr, "spike3_test_lcd: GL lifecycle check failed: %s\n", why);
		failures++;
	};
	{ spike3_gl unused(drm); }
	{
		spike3_gl none(drm);
		spike3_gl::display_config cfg;
		if (none.start(cfg, [](const std::string &) {})) fail("start without gl_dir should fail");
	}
	for (int run = 0; run < 2; run++) {
		std::string lines;
		bool started = false;
		{
			spike3_gl life(drm);
			spike3_gl::display_config cfg;
			cfg.gl_dir = gl_dir;
			started = life.start(cfg, [&](const std::string &line) { lines += line; lines += '\n'; });
		}
		if (!started) fail("start with ANGLE directory");
		else if (lines.find("gl: ANGLE EGL") == std::string::npos) fail("ANGLE did not initialize before cleanup");
	}
	return failures;
}


int check_profiles()
{
	int failures = 0;
	auto fail = [&](const char *why) {
		std::fprintf(stderr, "spike3_test_lcd: profile check failed: %s\n", why);
		failures++;
	};
	const spike3_profiles::facts &fallout = spike3_profiles::for_set("fallout_pro", "0.80.0");
	if (fallout.secondary_width != 800 || fallout.secondary_height != 480 || fallout.secondary_mirrored)
		fail("Fallout profile secondary display facts");
	unsigned w = 0, h = 0;
	int mirror = -1;
	if (!s3_secondary_display("fallout_pro", "0.80.0", &w, &h, &mirror))
		fail("s3_secondary_display did not report Fallout's secondary display");
	else if (w != 800 || h != 480 || mirror != 0)
		fail("s3_secondary_display returned wrong Fallout facts");
	if (s3_secondary_display("pokemon_le", "0.87.0", &w, &h, &mirror))
		fail("s3_secondary_display reported a secondary display for Pokemon LE");
	return failures;
}
} // anonymous namespace

int main()
{
	int failures = check_paths() + check_profiles();
	std::string gl_dir_utf8 = spike3_paths::from_environment("SPIKE3_ANGLE");
	if (gl_dir_utf8.empty()) gl_dir_utf8 = spike3_paths::from_environment("SPIKE2_ANGLE");
	if (gl_dir_utf8.empty()) {
		std::fprintf(stderr, "spike3_test_lcd: set SPIKE3_ANGLE to the ANGLE libEGL/libGLESv2 directory\n");
		return 1;
	}
	const char *gl_dir = gl_dir_utf8.c_str();

	spike3_memory mem;
	if (!mem.ok()) { std::fprintf(stderr, "spike3_test_lcd: guest memory reservation failed\n"); return 1; }
	spike3_drm drm(mem);
	drm.start(64, 48, 60);
	failures += check_gl_lifecycle(gl_dir, drm);

	// The source KMS buffer is larger than the LCD target: the readback must use its scaled FBO path.
	constexpr uint32_t src_w = 64, src_h = 48;
	constexpr uint32_t dst_w = 32, dst_h = 24;
	// PinMAME's 32-bit screen bitmap pads each row by 16 pixels on each side. Allocate both
	// surfaces once with room for the largest pitch, then change the configured pitches mid-session.
	constexpr uint32_t stride = (dst_w + 2 * 16) * 4;
	constexpr uint32_t stride2 = (dst_w + 2 * 16 + 8) * 4;
	constexpr uint32_t max_stride = (dst_w + 2 * 16 + 16) * 4;
	constexpr uint32_t stride_changed = (dst_w + 2 * 16 + 4) * 4;
	constexpr uint32_t stride2_changed = (dst_w + 2 * 16 + 12) * 4;
	constexpr uint8_t sentinel = 0xA5;

	spike3_gl::impl gl(drm);
	gl.cfg.gl_dir = gl_dir;
	gl.cfg.bgra = true;
	gl.cfg.lcd_width = dst_w;
	gl.cfg.lcd_height = dst_h;
	gl.cfg.lcd_stride = stride;
	std::vector<uint8_t> storage(size_t(max_stride) * dst_h, sentinel);
	gl.cfg.lcd_storage = storage;
	gl.cfg.secondary_lcd_width = dst_w;
	gl.cfg.secondary_lcd_height = dst_h;
	gl.cfg.secondary_lcd_stride = stride2;
	std::vector<uint8_t> storage2(size_t(max_stride) * dst_h, sentinel);
	gl.cfg.secondary_lcd_storage = storage2;
	bool delivered = false, delivered2 = false;
	const uint8_t *primary_pixels = nullptr, *secondary_pixels = nullptr;
	gl.cfg.on_frame = [&](const uint8_t *pixels, uint32_t w, uint32_t h, uint64_t, uint64_t) {
		if (w == dst_w && h == dst_h) { delivered = true; primary_pixels = pixels; }
	};
	gl.cfg.on_secondary_frame = [&](const uint8_t *pixels, uint32_t w, uint32_t h, uint64_t, uint64_t) {
		if (w == dst_w && h == dst_h) { delivered2 = true; secondary_pixels = pixels; }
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
	auto wait_readback = [&](bool secondary, bool &got) {
		for (int i = 0; i < 500 && !got; i++) {
			gl.read_frame(bo, secondary, uint64_t(i) * 1000000);
			if (!got) std::this_thread::sleep_for(std::chrono::milliseconds(1));
		}
	};
	wait_readback(false, delivered);
	if (!delivered) {
		std::fprintf(stderr, "spike3_test_lcd: no primary frame was delivered\n%s", lines.c_str());
		return 1;
	}
	wait_readback(true, delivered2);
	if (!delivered2) {
		std::fprintf(stderr, "spike3_test_lcd: no secondary frame was delivered\n%s", lines.c_str());
		return 1;
	}

	// failures already carries the path and GL lifecycle checks
	auto fail = [&](const char *why, uint32_t x, uint32_t y, const char *surface) {
		if (failures++ < 8) std::fprintf(stderr, "spike3_test_lcd: %s on %s at (%u,%u)\n", why, surface, x, y);
	};
	auto verify_surface = [&](const std::vector<uint8_t> &pixels, uint32_t pitch, const char *surface) {
		for (uint32_t y = 0; y < dst_h; y++) {
			const uint8_t *row = &pixels[size_t(y) * pitch];
			for (uint32_t x = 0; x < dst_w; x++) {
				const int quadrant = (y >= dst_h / 2 ? 2 : 0) + (x >= dst_w / 2 ? 1 : 0);
				const uint8_t *p = row + size_t(x) * 4;
				// BGRA bytes of the quadrant's colour, followed by the source's opaque alpha.
				if (p[0] != colors[quadrant][2] || p[1] != colors[quadrant][1] || p[2] != colors[quadrant][0]) {
					fail("wrong BGRA pixel", x, y, surface);
					if (failures >= 8) break;
				} else if (p[3] != 0xFF) {
					fail("wrong alpha byte", x, y, surface);
					if (failures >= 8) break;
				}
			}
			for (uint32_t i = dst_w * 4; i < pitch; i++)
				if (row[i] != sentinel) fail("row padding was overwritten", i / 4, y, surface);
		}
		for (size_t i = size_t(pitch) * dst_h; i < pixels.size(); i++)
			if (pixels[i] != sentinel) fail("tail padding was overwritten", 0, 0, surface);
	};
	verify_surface(storage, stride, "primary");
	verify_surface(storage2, stride2, "secondary");

	// Change both pitches while the surfaces stay in place. The readback must use the new pitches
	// on the next frames, keep writing into the same storage buffers, and leave padding untouched.
	std::fill(storage.begin(), storage.end(), sentinel);
	std::fill(storage2.begin(), storage2.end(), sentinel);
	gl.cfg.lcd_stride = stride_changed;
	gl.cfg.secondary_lcd_stride = stride2_changed;
	delivered = delivered2 = false;
	wait_readback(false, delivered);
	if (!delivered) {
		std::fprintf(stderr, "spike3_test_lcd: no primary frame was delivered after stride change\n%s", lines.c_str());
		return 1;
	}
	wait_readback(true, delivered2);
	if (!delivered2) {
		std::fprintf(stderr, "spike3_test_lcd: no secondary frame was delivered after stride change\n%s", lines.c_str());
		return 1;
	}
	if (primary_pixels != storage.data()) fail("primary storage changed during stride change", 0, 0, "primary");
	if (secondary_pixels != storage2.data()) fail("secondary storage changed during stride change", 0, 0, "secondary");
	verify_surface(storage, stride_changed, "primary after stride change");
	verify_surface(storage2, stride2_changed, "secondary after stride change");

	// A mirrored secondary display (Spike 2's mirrored topper): left/right quadrants swap, padding stays
	// untouched, and the primary is unchanged.
	std::fill(storage.begin(), storage.end(), sentinel);
	std::fill(storage2.begin(), storage2.end(), sentinel);
	gl.cfg.secondary_mirrored = true;
	delivered = delivered2 = false;
	wait_readback(false, delivered);
	wait_readback(true, delivered2);
	if (!delivered) {
		std::fprintf(stderr, "spike3_test_lcd: no primary frame was delivered when mirrored\n%s", lines.c_str());
		return 1;
	}
	if (!delivered2) {
		std::fprintf(stderr, "spike3_test_lcd: no secondary frame was delivered when mirrored\n%s", lines.c_str());
		return 1;
	}
	verify_surface(storage, stride_changed, "primary with mirrored secondary");
	for (uint32_t y = 0; y < dst_h; y++) {
		const uint8_t *row = &storage2[size_t(y) * stride2_changed];
		for (uint32_t x = 0; x < dst_w; x++) {
			const int quadrant = (y >= dst_h / 2 ? 2 : 0) + (x < dst_w / 2 ? 1 : 0);
			const uint8_t *p = row + size_t(x) * 4;
			if (p[0] != colors[quadrant][2] || p[1] != colors[quadrant][1] || p[2] != colors[quadrant][0])
				fail("wrong mirrored BGRA pixel", x, y, "mirrored secondary");
			else if (p[3] != 0xFF)
				fail("wrong mirrored alpha byte", x, y, "mirrored secondary");
		}
		for (uint32_t i = dst_w * 4; i < stride2_changed; i++)
			if (row[i] != sentinel) fail("mirrored row padding was overwritten", i / 4, y, "mirrored secondary");
	}
	for (size_t i = size_t(stride2_changed) * dst_h; i < storage2.size(); i++)
		if (storage2[i] != sentinel) fail("mirrored tail padding was overwritten", 0, 0, "mirrored secondary");
	if (failures) std::fprintf(stderr, "spike3_test_lcd: %d check(s) failed\n", failures);

	gl.api.glDeleteTextures(1, &texture);
	if (gl.display && gl.api.eglMakeCurrent) gl.api.eglMakeCurrent(gl.display, nullptr, nullptr, nullptr);
	for (const auto &item : gl.contexts)
		if (item.second) gl.api.eglDestroyContext(gl.display, item.second);
	if (gl.window_surface) gl.api.eglDestroySurface(gl.display, gl.window_surface);
	if (gl.pbuffer) gl.api.eglDestroySurface(gl.display, gl.pbuffer);
#ifdef _WIN32
	if (gl.display && gl.api.eglTerminate) gl.api.eglTerminate(gl.display);
#endif
	return failures ? 1 : 0;
}
