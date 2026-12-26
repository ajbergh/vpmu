// license:BSD-3-Clause

// PinMAME Spike 3 subsystem - the LCD: the host's GBM, EGL and OpenGL ES for the game. See spike3_hle_gl.h
// This file is the host side: ANGLE, the per-thread binding, the flip and the frame read back. The libraries'
// functions are in spike3_hle_gl_egl.cpp (GBM and EGL) and spike3_hle_gl_gles.cpp (OpenGL ES).

#include "spike3_gl_impl.h"
#include "../wpc/core_rgb_cxx.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>

using namespace spike3_glhost;

namespace {

// The context the host itself keeps: every game context shares its textures, and the frame is read in it
constexpr uint64_t ROOT = 1;

const EGLint PBUFFER_CONFIG[] = { EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8, EGL_DEPTH_SIZE, 24,
	EGL_STENCIL_SIZE, 8, EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT, EGL_NONE };

} // anonymous namespace

spike3_gl::spike3_gl(spike3_drm &drm) : m_impl(std::make_unique<impl>(drm)) {}
spike3_gl::~spike3_gl()
{
	auto &s = *m_impl;
	if (!s.display || !s.api.eglMakeCurrent) return;
	if (s.host_bound.context) s.api.eglMakeCurrent(s.display, nullptr, nullptr, nullptr);
	for (const auto &item : s.contexts) if (item.second) s.api.eglDestroyContext(s.display, item.second);
	if (s.window_surface) s.api.eglDestroySurface(s.display, s.window_surface);
	if (s.pbuffer) s.api.eglDestroySurface(s.display, s.pbuffer);
}

uint64_t spike3_gl::delivered() const { return m_impl->delivered; }

bool spike3_gl::drawing() const { return m_impl->host; }
uint64_t spike3_gl::frames() const { return m_impl->flips; }

void spike3_gl::impl::note_once(const std::string &key, const std::string &line)
{
	if (noted[key]) return;
	noted[key] = true;
	log(line);
}

bool spike3_gl::impl::start_host()
{
	std::string error;
	if (cfg.gl_dir.empty()) return false;
	if (!open_host(api, cfg.gl_dir, error)) { log("gl: " + error + " - nothing is drawn"); return false; }
	display = api.eglGetDisplay(nullptr);
	EGLint major = 0, minor = 0, n = 0;
	if (!display || !api.eglInitialize(display, &major, &minor)) { log("gl: eglInitialize failed - nothing is drawn"); return false; }
	api.eglBindAPI(EGL_OPENGL_ES_API);
	if (!api.eglChooseConfig(display, PBUFFER_CONFIG, &config, 1, &n) || n < 1) { log("gl: no EGL config for an OpenGL ES 3 pbuffer - nothing is drawn"); return false; }
	const EGLint pb[] = { EGL_WIDTH, 16, EGL_HEIGHT, 16, EGL_NONE };
	pbuffer = api.eglCreatePbufferSurface(display, config, pb);
	// ES 3.1 as the game's board has it, else 3.0
	void *root = nullptr;
	int minor_got = 0;
	for (int m = 1; m >= 0 && !root; m--) {
		const EGLint attrs[] = { EGL_CONTEXT_MAJOR_VERSION, 3, EGL_CONTEXT_MINOR_VERSION, m, EGL_NONE };
		root = api.eglCreateContext(display, config, nullptr, attrs);
		minor_got = m;
	}
	if (!pbuffer || !root) { log("gl: the host's context could not be made - nothing is drawn"); return false; }
	contexts[ROOT] = root;
	share_root = root;
	if (!api.eglMakeCurrent(display, pbuffer, pbuffer, root)) { log("gl: eglMakeCurrent failed - nothing is drawn"); return false; }
	host_bound.context = ROOT;
	if (cfg.native_window) {
		window_surface = api.eglCreateWindowSurface(display, config, cfg.native_window, nullptr);
		if (window_surface && api.eglMakeCurrent(display, window_surface, window_surface, root)) {
			api.eglSwapInterval(display, 0); // the emulation loop owns the playback clock
			log("gl: direct EGL window presentation");
		} else {
			if (window_surface) api.eglDestroySurface(display, window_surface);
			window_surface = nullptr;
			log("gl: window surface unavailable, using CPU readback");
		}
	}
	const char *ext = reinterpret_cast<const char *>(api.glGetString(GL_EXTENSIONS));
	const char *renderer = reinterpret_cast<const char *>(api.glGetString(GL_RENDERER));
	etc1 = ext && std::strstr(ext, "GL_OES_compressed_ETC1_RGB8_texture");
	read_bgra = ext && std::strstr(ext, "GL_EXT_read_format_bgra");
	log("gl: ANGLE EGL " + std::to_string(major) + "." + std::to_string(minor) + ", OpenGL ES 3." + std::to_string(minor_got) + " on " +
		(renderer ? renderer : "?") + " - the LCD is drawn by the host" + (read_bgra ? "" : "; frames read back as RGBA"));
	return true;
}

// The guest context's host context current on the host (the host has one thread: a call from a thread
// bound to something else rebinds first)
void spike3_gl::impl::make_current(uint64_t context)
{
	if (host_bound.context == context) return;
	auto it = contexts.find(context);
	void *ctx = it == contexts.end() ? nullptr : it->second;
	void *surface = context == ROOT && window_surface ? window_surface : (ctx ? pbuffer : nullptr);
	if (!api.eglMakeCurrent(display, surface, surface, ctx))
		note_once("makecurrent", "gl: eglMakeCurrent failed (" + std::to_string(api.eglGetError()) + ")");
	host_bound.context = context;
}

spike3_glhost::host_api &spike3_gl::impl::gl(call &c)
{
	auto it = bound.find(c.tid());
	if (it != bound.end()) make_current(it->second.context);
	return api;
}

// After gl(c), before a draw: true if no program is in use, and the draw is then not sent. GLES draws nothing
// then; ANGLE and Mesa refuse the draw (GL_INVALID_OPERATION), but a driver may still read every enabled
// vertex array, which are the game's own memory
bool spike3_gl::impl::no_program(call &c)
{
	auto it = program.find(host_bound.context);
	if (it != program.end() && it->second) return false;
	draw_error.insert(host_bound.context);
	note_once("noprogram", "gl: a draw with no program in use is not sent to the host (GLES draws nothing for it)");
	(void)c;
	return true;
}

// ---------------------------------------------------------------- the frame

// The game flipped to a framebuffer: the buffer object behind it is the picture, and its texture holds
// what the game drew. Read in the host's own context (textures are shared; framebuffers are not)
void spike3_gl::impl::present(uint32_t fb, bool page_flip, uint64_t now_ns)
{
	(void)page_flip;
	flips++;
	if (flips == 1 || flips % 600 == 0)
		log("gl: frame " + std::to_string(flips) + " flipped at " + std::to_string(now_ns / 1000000) + " ms");
	if (!host) return;
	if (cfg.want_frame && !cfg.want_frame(flips, now_ns)) return;
	const uint32_t handle = drm.handle_of_framebuffer(fb);
	const auto h = bo_by_handle.find(handle);
	if (h == bo_by_handle.end()) { note_once("flip-nobo", "gl: a flip to a framebuffer that is no buffer object of the game's GBM"); return; }
	const buffer_object &bo = bos[h->second];
	if (!bo.texture) { note_once("flip-notex", "gl: a flip to a buffer the game has drawn nothing into yet"); return; }
	if (window_surface) {
		make_current(ROOT);
		if (!rb.fbo) api.glGenFramebuffers(1, &rb.fbo);
		constexpr GLenum read_fb = 0x8ca8, color_attachment = 0x8ce0, color_bit = 0x4000, linear = 0x2601;
		api.glBindFramebuffer(read_fb, rb.fbo);
		api.glFramebufferTexture2D(read_fb, color_attachment, GL_TEXTURE_2D, bo.texture, 0);
		// KMS row zero is the top row. EGL window coordinates start at the bottom.
		api.glBlitFramebuffer(0, 0, bo.width, bo.height, 0, cfg.window_height, cfg.window_width, 0, color_bit, linear);
		api.glBindFramebuffer(read_fb, 0);
		if (!api.glGetError() && api.eglSwapBuffers(display, window_surface)) {
			delivered++;
			return;
		}
		log("gl: direct presentation failed, using CPU readback");
		api.eglMakeCurrent(display, pbuffer, pbuffer, share_root);
		api.eglDestroySurface(display, window_surface);
		window_surface = nullptr;
	}
	read_frame(bo, now_ns);
}

void spike3_gl::impl::read_frame(const buffer_object &bo, uint64_t now_ns)
{
	// PinMAME's host display may be smaller than the guest KMS surface.
	// Scale before readback so only the host's pixels cross the GPU boundary.
	const bool scale = !cfg.lcd_storage.empty() && (bo.width != cfg.lcd_width || bo.height != cfg.lcd_height);
	const uint32_t w = scale ? cfg.lcd_width : bo.width, h = scale ? cfg.lcd_height : bo.height;
	const size_t row = size_t(w) * 4, bytes = row * h;
	if (!w || !h) return;
	make_current(ROOT);
	// The rows are kept in GL's order, which is the picture's: the game draws into the buffer's texture upside
	// down, as KMS scans the buffer's memory out with its first row on top (the first run of this, which flipped
	// them as a window's frame is flipped, showed the boot screen upside down).
	// b,g,r,x frames (cfg.bgra): read back so, or swapped while the rows are copied
	const GLenum format = cfg.bgra && read_bgra && !scale ? GL_BGRA_EXT : GL_RGBA;
	const bool swap = cfg.bgra && format == GL_RGBA;
	const auto copy_row = [&](uint8_t *dst, const uint8_t *src) {
		if (swap) core_rgba_to_xrgb(reinterpret_cast<UINT32 *>(dst), src, int(w)); // r,g,b,a to 0x00RRGGBB words (SIMD)
		else std::memcpy(dst, src, row);
	};
	uint8_t *out;
	if (w == cfg.lcd_width && h == cfg.lcd_height && cfg.lcd_storage.size() == bytes) out = cfg.lcd_storage.data();
	else { scratch.resize(bytes); out = scratch.data(); }

	GLint prev_fb = 0, prev_pack = 0;
	api.glGetIntegerv(GL_FRAMEBUFFER_BINDING, &prev_fb);
	api.glGetIntegerv(GL_PIXEL_PACK_BUFFER_BINDING, &prev_pack);
	if (!rb.fbo) api.glGenFramebuffers(1, &rb.fbo);
	api.glBindFramebuffer(GL_FRAMEBUFFER, rb.fbo);
	api.glFramebufferTexture2D(GL_FRAMEBUFFER, 0x8CE0 /* COLOR_ATTACHMENT0 */, GL_TEXTURE_2D, bo.texture, 0);
	if (scale) {
		constexpr GLenum draw_fb = 0x8ca9, color_attachment = 0x8ce0, color_bit = 0x4000, linear = 0x2601;
		if (!rb.scaled_fbo) {
			GLint prev_texture = 0;
			api.glGetIntegerv(GL_TEXTURE_BINDING_2D, &prev_texture);
			api.glGenTextures(1, &rb.scaled_texture);
			api.glBindTexture(GL_TEXTURE_2D, rb.scaled_texture);
			api.glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
			api.glBindTexture(GL_TEXTURE_2D, GLuint(prev_texture));
			api.glGenFramebuffers(1, &rb.scaled_fbo);
			api.glBindFramebuffer(draw_fb, rb.scaled_fbo);
			api.glFramebufferTexture2D(draw_fb, color_attachment, GL_TEXTURE_2D, rb.scaled_texture, 0);
		}
		api.glBindFramebuffer(draw_fb, rb.scaled_fbo);
		api.glBlitFramebuffer(0, 0, bo.width, bo.height, 0, 0, w, h, color_bit, linear);
		api.glBindFramebuffer(GL_FRAMEBUFFER, rb.scaled_fbo);
	}
	// what the game drew has to be there: its context's commands go first
	if (api.glFlush) api.glFlush();
	bool got = false;
	if (api.glMapBufferRange && api.glUnmapBuffer) {
		if (rb.bytes != bytes) {
			if (rb.bytes) {
				api.glDeleteBuffers(PBOS, rb.pbo);
				for (GLsync &f : rb.fence) { if (f) api.glDeleteSync(f); f = nullptr; }
			}
			api.glGenBuffers(PBOS, rb.pbo);
			for (GLuint b : rb.pbo) { api.glBindBuffer(GL_PIXEL_PACK_BUFFER, b); api.glBufferData(GL_PIXEL_PACK_BUFFER, GLsizeiptr(bytes), nullptr, GL_STREAM_READ); }
			rb.bytes = uint32_t(bytes);
			rb.next = 0;
		}
		// this frame into the next buffer; out of the others the newest the GPU has finished. A frame it has
		// not finished by the time its buffer comes round again is dropped
		const int n = PBOS, cur = rb.next;
		if (rb.fence[cur]) { api.glDeleteSync(rb.fence[cur]); rb.fence[cur] = nullptr; }
		api.glBindBuffer(GL_PIXEL_PACK_BUFFER, rb.pbo[cur]);
		api.glReadPixels(0, 0, GLsizei(w), GLsizei(h), format, GL_UNSIGNED_BYTE, nullptr);
		rb.fence[cur] = api.glFenceSync(0x9117 /* GL_SYNC_GPU_COMMANDS_COMPLETE */, 0);
		// the host draws into no window, so nothing else sends the frame's commands before the next flip
		// looks at its fence
		api.glFlush();
		rb.next = (cur + 1) % n;
		for (int k = 1; k < n; k++) {
			const int i = (cur - k + n) % n;
			if (!rb.fence[i]) continue;
			// GL_SYNC_FLUSH_COMMANDS_BIT, no wait: GL_ALREADY_SIGNALED or GL_CONDITION_SATISFIED
			const GLenum st = api.glClientWaitSync(rb.fence[i], 0x1, 0);
			if (st != 0x911A && st != 0x911C) continue;
			api.glBindBuffer(GL_PIXEL_PACK_BUFFER, rb.pbo[i]);
			if (const uint8_t *p = static_cast<const uint8_t *>(api.glMapBufferRange(GL_PIXEL_PACK_BUFFER, 0, GLsizeiptr(bytes), GL_MAP_READ_BIT))) {
				for (uint32_t y = 0; y < h; y++) copy_row(out + size_t(y) * row, p + size_t(y) * row);
				api.glUnmapBuffer(GL_PIXEL_PACK_BUFFER);
				got = true;
			}
			for (int j = k; j < n; j++) {
				const int o = (cur - j + n) % n;
				if (rb.fence[o]) { api.glDeleteSync(rb.fence[o]); rb.fence[o] = nullptr; }
			}
			break;
		}
		api.glBindBuffer(GL_PIXEL_PACK_BUFFER, GLuint(prev_pack));
	} else {
		std::vector<uint8_t> pixels(bytes);
		api.glReadPixels(0, 0, GLsizei(w), GLsizei(h), format, GL_UNSIGNED_BYTE, pixels.data());
		for (uint32_t y = 0; y < h; y++) copy_row(out + size_t(y) * row, &pixels[size_t(y) * row]);
		got = true;
	}
	api.glBindFramebuffer(GL_FRAMEBUFFER, GLuint(prev_fb));
	if (!got || !cfg.on_frame) return;
	delivered++;
	cfg.on_frame(out, w, h, flips, now_ns);
}

// ---------------------------------------------------------------- the libraries

// The three libraries the game links, at the paths its dynamic linker finds Mesa's (the machine's own are
// under /usr/lib64 and /usr/lib): a function goes to the library its name says. Everything the game imports
// from them, and the extensions it asks eglGetProcAddress for, are listed here; the host's file has none of them
std::vector<spike3_hle::stand_in> spike3_gl::libraries()
{
	impl &s = *m_impl;
	std::vector<std::pair<std::string, spike3_hle::handler>> all;
	s.add_gbm(all);
	s.add_egl(all);
	s.add_gles(all);
	std::vector<spike3_hle::stand_in> out(3);
	const char *const names[3] = { "libgbm.so.1", "libEGL.so.1", "libGLESv2.so.2" };
	for (int i = 0; i < 3; i++) { out[size_t(i)].soname = names[i]; out[size_t(i)].path = std::string("/usr/lib64/") + names[i]; }
	for (auto &f : all) {
		const bool gbm = f.first.compare(0, 4, "gbm_") == 0, egl = f.first.compare(0, 3, "egl") == 0;
		out[gbm ? 0 : egl ? 1 : 2].functions.push_back(std::move(f));
	}
	return out;
}

bool spike3_gl::start(const display_config &cfg, std::function<void (const std::string &)> log)
{
	impl &s = *m_impl;
	s.cfg = cfg;
	s.video = cfg.video_frames;
	s.log_fn = std::move(log);
	s.host = s.start_host();
	s.drm.on_show([&s](uint32_t, uint32_t fb, bool page_flip, uint64_t now_ns) { s.present(fb, page_flip, now_ns); });
	return s.host;
}
