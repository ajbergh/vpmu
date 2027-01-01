// license:BSD-3-Clause

// PinMAME Spike 3 subsystem - the LCD: the host's GBM, EGL and OpenGL ES for the game. See spike3_hle_gl.h
// This file is the host side: ANGLE, the per-thread binding, the flip and the frame read back. The libraries'
// functions are in spike3_hle_gl_egl.cpp (GBM and EGL) and spike3_hle_gl_gles.cpp (OpenGL ES).

#include "spike3_gl_impl.h"
#include "spike3_paths.h"
#include "../wpc/core_rgb_cxx.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <filesystem>

using namespace spike3_glhost;

namespace {

// The context the host itself keeps: every game context shares its textures, and the frame is read in it
constexpr uint64_t ROOT = 1;

const EGLint PBUFFER_CONFIG[] = { EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8, EGL_DEPTH_SIZE, 24,
	EGL_STENCIL_SIZE, 8, EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT, EGL_NONE };

// A persistent per-user cache directory for linked shader programs. SPIKE3_SHADER_CACHE overrides it
// (empty or "0" disables the cache). Cache paths are kept as UTF-8 consistently on all platforms.
std::string path_utf8(const std::filesystem::path &p)
{
	return spike3_paths::to_utf8(p);
}

std::string shader_cache_path()
{
	if (spike3_paths::environment_present("SPIKE3_SHADER_CACHE")) {
		const std::string env = spike3_paths::from_environment("SPIKE3_SHADER_CACHE");
		if (env.empty() || env == "0") return "";
		return path_utf8(spike3_paths::from_utf8(env));
	}
#ifdef _WIN32
	if (const std::string local = spike3_paths::from_environment("LOCALAPPDATA"); !local.empty())
		return path_utf8(spike3_paths::from_utf8(local) / "VPMU" / "shader-cache");
	if (const std::string temp = spike3_paths::from_environment("TEMP"); !temp.empty())
		return path_utf8(spike3_paths::from_utf8(temp) / "VPMU" / "shader-cache");
#else
	if (const std::string xdg = spike3_paths::from_environment("XDG_CACHE_HOME"); !xdg.empty())
		return path_utf8(spike3_paths::from_utf8(xdg) / "vpmu" / "shader-cache");
	if (const std::string home = spike3_paths::from_environment("HOME"); !home.empty())
		return path_utf8(spike3_paths::from_utf8(home) / ".cache" / "vpmu" / "shader-cache");
	if (const std::string temp = spike3_paths::from_environment("TMPDIR"); !temp.empty())
		return path_utf8(spike3_paths::from_utf8(temp) / "vpmu-shader-cache");
#endif
	return {};
}

} // anonymous namespace

spike3_gl::spike3_gl(spike3_drm &drm) : m_impl(std::make_unique<impl>(drm)) {}
spike3_gl::~spike3_gl()
{
	if (!m_impl) return;
	auto &s = *m_impl;
	if (s.host_init.joinable()) s.host_init.join();
	s.flush_logs();
	s.drm.on_show(nullptr);
	if (s.display) {
		if (s.api.eglMakeCurrent) s.api.eglMakeCurrent(s.display, nullptr, nullptr, nullptr);
		if (s.api.eglDestroyContext)
			for (const auto &item : s.contexts) if (item.second) s.api.eglDestroyContext(s.display, item.second);
		s.contexts.clear();
		if (s.window_surface && s.api.eglDestroySurface) s.api.eglDestroySurface(s.display, s.window_surface);
		s.window_surface = nullptr;
		if (s.pbuffer && s.api.eglDestroySurface) s.api.eglDestroySurface(s.display, s.pbuffer);
		s.pbuffer = nullptr;
#ifdef _WIN32
		// On Windows the display is ANGLE's own: the game's last off-screen surface stays allocated until terminated.
		// Elsewhere it can be the system's and another part of the host program may still use it.
		if (s.api.eglTerminate) s.api.eglTerminate(s.display);
#endif
	}
	s.display = nullptr;
	s.config = nullptr;
	s.share_root = nullptr;
	s.host_bound.context = 0;
}

uint64_t spike3_gl::delivered() const { return m_impl->delivered; }

bool spike3_gl::drawing() const
{
	m_impl->flush_logs();
	return m_impl->host_libs && m_impl->host.available();
}
uint64_t spike3_gl::frames() const { return m_impl->flips; }

void spike3_gl::impl::note_once(const std::string &key, const std::string &line)
{
	if (noted[key]) return;
	noted[key] = true;
	log(line);
}

void spike3_gl::impl::queue_log(const std::string &line)
{
	std::lock_guard<std::mutex> lock(log_queue_lock);
	pending_logs.push_back(line);
}

void spike3_gl::impl::flush_logs()
{
	std::vector<std::string> lines;
	{
		std::lock_guard<std::mutex> lock(log_queue_lock);
		lines.swap(pending_logs);
	}
	for (const std::string &line : lines) log(line);
}

bool spike3_gl::impl::start_host_loaded()
{
	auto fail = [this](const std::string &line) {
		queue_log(line);
		host.finish(false);
		return false;
	};
	display = api.eglGetDisplay(nullptr);
	EGLint major = 0, minor = 0, n = 0;
	if (!display || !api.eglInitialize(display, &major, &minor)) { display = nullptr; return fail("gl: eglInitialize failed - nothing is drawn"); }
	api.eglBindAPI(EGL_OPENGL_ES_API);
	if (!api.eglChooseConfig(display, PBUFFER_CONFIG, &config, 1, &n) || n < 1) return fail("gl: no EGL config for an OpenGL ES 3 pbuffer - nothing is drawn");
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
	if (!pbuffer || !root) {
		if (root) api.eglDestroyContext(display, root);
		return fail("gl: the host's context could not be made - nothing is drawn");
	}
	contexts[ROOT] = root;
	share_root = root;
	if (!api.eglMakeCurrent(display, pbuffer, pbuffer, root)) return fail("gl: eglMakeCurrent failed - nothing is drawn");
	host_bound.context = ROOT;
	if (cfg.native_window) {
		window_surface = api.eglCreateWindowSurface(display, config, cfg.native_window, nullptr);
		if (window_surface && api.eglMakeCurrent(display, window_surface, window_surface, root)) {
			api.eglSwapInterval(display, 0); // the emulation loop owns the playback clock
			queue_log("gl: direct EGL window presentation");
		} else {
			if (window_surface) api.eglDestroySurface(display, window_surface);
			window_surface = nullptr;
			queue_log("gl: window surface unavailable, using CPU readback");
		}
	}
	const char *ext = reinterpret_cast<const char *>(api.glGetString(GL_EXTENSIONS));
	const char *renderer = reinterpret_cast<const char *>(api.glGetString(GL_RENDERER));
	const char *vendor = reinterpret_cast<const char *>(api.glGetString(GL_VENDOR));
	const char *version = reinterpret_cast<const char *>(api.glGetString(GL_VERSION));
	const char *shading = reinterpret_cast<const char *>(api.glGetString(GL_SHADING_LANGUAGE_VERSION));
	etc1 = ext && std::strstr(ext, "GL_OES_compressed_ETC1_RGB8_texture");
	read_bgra = ext && std::strstr(ext, "GL_EXT_read_format_bgra");
	shader_env = "spike3-shader-cache-v1\n";
	shader_env += std::string(vendor ? vendor : "") + "\n" + (renderer ? renderer : "") + "\n" +
		(version ? version : "") + "\n" + (shading ? shading : "") + "\n";
	shader_cache_dir = shader_cache_path();
	queue_log("gl: ANGLE EGL " + std::to_string(major) + "." + std::to_string(minor) + ", OpenGL ES 3." + std::to_string(minor_got) + " on " +
		(renderer ? renderer : "?") + " - the LCD is drawn by the host" + (read_bgra ? "" : "; frames read back as RGBA"));
	// The context is shared; unbind it from this init thread so the emulation thread binds it on first use
	if (api.eglMakeCurrent && !api.eglMakeCurrent(display, nullptr, nullptr, nullptr))
		return fail("gl: eglMakeCurrent failed - nothing is drawn");
	host_bound.context = 0;
	host.finish(true);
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
	else if (host_bound.context == 0) make_current(ROOT);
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
void spike3_gl::impl::present(uint32_t crtc, uint32_t fb, bool page_flip, uint64_t now_ns)
{
	(void)page_flip;
	const bool secondary = drm.has_secondary() && crtc == spike3_drm::CRTC_SECONDARY;
	if (secondary) {
		flips2++;
		if (!cfg.on_secondary_frame && cfg.secondary_lcd_storage.empty()) return;
		if (flips2 == 1 || flips2 % 600 == 0)
			log("gl: secondary frame " + std::to_string(flips2) + " flipped at " + std::to_string(now_ns / 1000000) + " ms");
		if (!host) return;
		const uint32_t handle = drm.handle_of_framebuffer(fb);
		const auto h = bo_by_handle.find(handle);
		if (h == bo_by_handle.end()) { note_once("flip-nobo2", "gl: a secondary flip to a framebuffer that is no buffer object of the game's GBM"); return; }
		const buffer_object &bo = bos[h->second];
		if (!bo.texture) { note_once("flip-notex2", "gl: a secondary flip to a buffer the game has drawn nothing into yet"); return; }
		read_frame(bo, true, now_ns);
		return;
	}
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
	read_frame(bo, false, now_ns);
}

void spike3_gl::impl::read_frame(const buffer_object &bo, bool secondary, uint64_t now_ns)
{
	const uint32_t target_w = secondary ? cfg.secondary_lcd_width : cfg.lcd_width;
	const uint32_t target_h = secondary ? cfg.secondary_lcd_height : cfg.lcd_height;
	std::span<uint8_t> &storage = secondary ? cfg.secondary_lcd_storage : cfg.lcd_storage;
	auto &callback = secondary ? cfg.on_secondary_frame : cfg.on_frame;
	auto &frame_count = secondary ? flips2 : flips;
	readback &r = secondary ? rb2 : rb;
	std::vector<uint8_t> &scratch_buf = secondary ? scratch2 : scratch;
	// PinMAME's host display may be smaller than the guest KMS surface.
	// Scale before readback so only the host's pixels cross the GPU boundary.
	const bool scale = !storage.empty() && (bo.width != target_w || bo.height != target_h);
	const uint32_t w = scale ? target_w : bo.width, h = scale ? target_h : bo.height;
	const size_t row = size_t(w) * 4, bytes = row * h;
	if (!w || !h) return;
	make_current(ROOT);
	// The rows are kept in GL's order, which is the picture's: the game draws into the buffer's texture upside
	// down, as KMS scans the buffer's memory out with its first row on top (the first run of this, which flipped
	// them as a window's frame is flipped, showed the boot screen upside down).
	// b,g,r,x frames (cfg.bgra): read back so, or swapped while the rows are copied. Scaled readback
	// requests BGRA too when the host supports it, avoiding a CPU RGBA -> XRGB conversion.
	const GLenum format = cfg.bgra && read_bgra ? GL_BGRA_EXT : GL_RGBA;
	const bool swap = cfg.bgra && format == GL_RGBA;
	const auto copy_row = [&](uint8_t *dst, const uint8_t *src) {
		if (swap) core_rgba_to_xrgb(reinterpret_cast<UINT32 *>(dst), src, int(w)); // r,g,b,a to 0x00RRGGBB words (SIMD)
		else std::memcpy(dst, src, row);
	};
	const size_t storage_stride = secondary ? (cfg.secondary_lcd_stride ? cfg.secondary_lcd_stride : row)
		: (cfg.lcd_stride ? cfg.lcd_stride : row);
	uint8_t *out;
	if (w == target_w && h == target_h && storage.size() >= storage_stride * h) out = storage.data();
	else { scratch_buf.resize(bytes); out = scratch_buf.data(); }

	GLint prev_fb = 0, prev_pack = 0;
	api.glGetIntegerv(GL_FRAMEBUFFER_BINDING, &prev_fb);
	api.glGetIntegerv(GL_PIXEL_PACK_BUFFER_BINDING, &prev_pack);
	if (!r.fbo) api.glGenFramebuffers(1, &r.fbo);
	api.glBindFramebuffer(GL_FRAMEBUFFER, r.fbo);
	api.glFramebufferTexture2D(GL_FRAMEBUFFER, 0x8CE0 /* COLOR_ATTACHMENT0 */, GL_TEXTURE_2D, bo.texture, 0);
	if (scale) {
		constexpr GLenum draw_fb = 0x8ca9, color_attachment = 0x8ce0, color_bit = 0x4000, linear = 0x2601;
		if (!r.scaled_fbo) {
			GLint prev_texture = 0;
			api.glGetIntegerv(GL_TEXTURE_BINDING_2D, &prev_texture);
			api.glGenTextures(1, &r.scaled_texture);
			api.glBindTexture(GL_TEXTURE_2D, r.scaled_texture);
			api.glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
			api.glBindTexture(GL_TEXTURE_2D, GLuint(prev_texture));
			api.glGenFramebuffers(1, &r.scaled_fbo);
			api.glBindFramebuffer(draw_fb, r.scaled_fbo);
			api.glFramebufferTexture2D(draw_fb, color_attachment, GL_TEXTURE_2D, r.scaled_texture, 0);
		}
		api.glBindFramebuffer(draw_fb, r.scaled_fbo);
		api.glBlitFramebuffer(0, 0, bo.width, bo.height, 0, 0, w, h, color_bit, linear);
		api.glBindFramebuffer(GL_FRAMEBUFFER, r.scaled_fbo);
	}
	// what the game drew has to be there: its context's commands go first
	if (api.glFlush) api.glFlush();
	bool got = false;
	if (api.glMapBufferRange && api.glUnmapBuffer) {
		if (r.bytes != bytes) {
			if (r.bytes) {
				api.glDeleteBuffers(PBOS, r.pbo);
				for (GLsync &f : r.fence) { if (f) api.glDeleteSync(f); f = nullptr; }
			}
			api.glGenBuffers(PBOS, r.pbo);
			for (GLuint b : r.pbo) { api.glBindBuffer(GL_PIXEL_PACK_BUFFER, b); api.glBufferData(GL_PIXEL_PACK_BUFFER, GLsizeiptr(bytes), nullptr, GL_STREAM_READ); }
			r.bytes = uint32_t(bytes);
			r.next = 0;
		}
		// this frame into the next buffer; out of the others the newest the GPU has finished. A frame it has
		// not finished by the time its buffer comes round again is dropped
		const int n = PBOS, cur = r.next;
		if (r.fence[cur]) { api.glDeleteSync(r.fence[cur]); r.fence[cur] = nullptr; }
		api.glBindBuffer(GL_PIXEL_PACK_BUFFER, r.pbo[cur]);
		api.glReadPixels(0, 0, GLsizei(w), GLsizei(h), format, GL_UNSIGNED_BYTE, nullptr);
		r.fence[cur] = api.glFenceSync(0x9117 /* GL_SYNC_GPU_COMMANDS_COMPLETE */, 0);
		// the host draws into no window, so nothing else sends the frame's commands before the next flip
		// looks at its fence
		api.glFlush();
		r.next = (cur + 1) % n;
		for (int k = 1; k < n; k++) {
			const int i = (cur - k + n) % n;
			if (!r.fence[i]) continue;
			// GL_SYNC_FLUSH_COMMANDS_BIT, no wait: GL_ALREADY_SIGNALED or GL_CONDITION_SATISFIED
			const GLenum st = api.glClientWaitSync(r.fence[i], 0x1, 0);
			if (st != 0x911A && st != 0x911C) continue;
			api.glBindBuffer(GL_PIXEL_PACK_BUFFER, r.pbo[i]);
			if (const uint8_t *p = static_cast<const uint8_t *>(api.glMapBufferRange(GL_PIXEL_PACK_BUFFER, 0, GLsizeiptr(bytes), GL_MAP_READ_BIT))) {
				const size_t out_stride = (out == storage.data() && !storage.empty()) ? storage_stride : row;
				for (uint32_t y = 0; y < h; y++) copy_row(out + size_t(y) * out_stride, p + size_t(y) * row);
				api.glUnmapBuffer(GL_PIXEL_PACK_BUFFER);
				got = true;
			}
			for (int j = k; j < n; j++) {
				const int o = (cur - j + n) % n;
				if (r.fence[o]) { api.glDeleteSync(r.fence[o]); r.fence[o] = nullptr; }
			}
			break;
		}
		api.glBindBuffer(GL_PIXEL_PACK_BUFFER, GLuint(prev_pack));
	} else {
		std::vector<uint8_t> pixels(bytes);
		api.glReadPixels(0, 0, GLsizei(w), GLsizei(h), format, GL_UNSIGNED_BYTE, pixels.data());
		const size_t out_stride = (out == storage.data() && !storage.empty()) ? storage_stride : row;
		for (uint32_t y = 0; y < h; y++) copy_row(out + size_t(y) * out_stride, &pixels[size_t(y) * row]);
		got = true;
	}
	api.glBindFramebuffer(GL_FRAMEBUFFER, GLuint(prev_fb));
	if (got && secondary && cfg.secondary_mirrored) {
		const size_t out_stride = (out == storage.data() && !storage.empty()) ? storage_stride : row;
		for (uint32_t y = 0; y < h; y++) {
			uint8_t *line = out + size_t(y) * out_stride;
			for (uint32_t x = 0; x < w / 2; x++) {
				uint8_t *a = line + size_t(x) * 4, *b = line + size_t(w - 1 - x) * 4;
				for (int k = 0; k < 4; k++) std::swap(a[k], b[k]);
			}
		}
	}
	if (!got || !callback) return;
	delivered++;
	callback(out, w, h, frame_count, now_ns);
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
	if (s.host_init.joinable()) s.host_init.join();
	s.flush_logs();
	s.cfg = cfg;
	s.video = cfg.video_frames;
	s.log_fn = std::move(log);
	s.video_textures.clear();
	s.bound_2d.clear();
	s.shaders.clear();
	s.programs.clear();
	s.shader_env.clear();
	s.shader_cache_dir.clear();
	s.shader_cache_hits = s.shader_cache_misses = 0;
	s.host.reset();
	s.host.on_ready = [&s] { s.flush_logs(); };
	s.host_libs = false;
	s.drm.on_show([&s](uint32_t crtc, uint32_t fb, bool page_flip, uint64_t now_ns) { s.present(crtc, fb, page_flip, now_ns); });
	std::string error;
	if (cfg.gl_dir.empty()) { s.host.finish(false); return false; }
	if (!open_host(s.api, cfg.gl_dir, error)) {
		s.log("gl: " + error + " - nothing is drawn");
		s.host.finish(false);
		return false;
	}
	s.host_libs = true;
	s.host_init = std::thread([&s] { s.start_host_loaded(); });
	return true;
}
