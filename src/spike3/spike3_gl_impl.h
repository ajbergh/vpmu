// license:BSD-3-Clause

// PinMAME Spike 3 subsystem - the state spike3_hle_gl*.cpp share. Private to them. See spike3_hle_gl.h

#pragma once

#include "spike3_gl_host.h"
#include "spike3_hle_gl.h"
#include "spike3_hle_video.h"

#include <atomic>
#include <condition_variable>
#include <map>
#include <mutex>
#include <set>
#include <thread>
#include <utility>

struct spike3_gl::impl
{
	using call = spike3_hle::call;
	using host_api = spike3_glhost::host_api;
	using GLuint = spike3_glhost::GLuint;
	using GLsync = spike3_glhost::GLsync;

	// What a guest thread has made current (a guest context handle; 0 none)
	struct binding { uint64_t context = 0; bool operator==(const binding &o) const { return context == o.context; } };

	// A GBM buffer object: bookkeeping, with a KMS dumb buffer behind it that the game's AddFB names
	struct buffer_object
	{
		uint32_t width = 0, height = 0, format = 0, stride = 0, handle = 0, fd = 0;
		uint64_t addr = 0, device = 0, user_data = 0, destroy = 0;
		GLuint texture = 0; // the texture the game draws this buffer's picture into (0 until it does)
	};
	// An EGLImage: a buffer object (0: a video picture, or a size only), and the size the game said
	struct image
	{
		uint64_t bo = 0;
		uint32_t width = 0, height = 0, plane_fd = 0, fourcc = 0;
		std::shared_ptr<const spike3_video_frames::frame> video; // the decoded picture a sentinel fd names
	};

	// ANGLE starts on a worker thread (its eglInitialize/context creation is the slow part of host
	// bring-up). Any host GL use waits for that thread to finish, while the guest's own dynamic linker
	// and Godot startup run in the meantime.
	struct host_state
	{
		mutable std::mutex lock;
		mutable std::condition_variable cv;
		mutable std::atomic<bool> ready{ false }, ok{ false }, notified{ false };
		std::function<void ()> on_ready; // main-thread callback (flushes worker-queued log lines)
		bool wait() const
		{
			if (!ready.load(std::memory_order_acquire)) {
				std::unique_lock<std::mutex> lk(lock);
				cv.wait(lk, [this] { return ready.load(std::memory_order_acquire); });
			}
			if (!notified.exchange(true, std::memory_order_acq_rel) && on_ready) on_ready();
			return ok.load(std::memory_order_acquire);
		}
		operator bool() const { return wait(); }
		bool available() const { return !ready.load(std::memory_order_acquire) || ok.load(std::memory_order_acquire); }
		void finish(bool success)
		{
			{
				std::lock_guard<std::mutex> lk(lock);
				ok.store(success, std::memory_order_relaxed);
				ready.store(true, std::memory_order_release);
			}
			cv.notify_all();
		}
		void reset()
		{
			std::lock_guard<std::mutex> lk(lock);
			ready.store(false, std::memory_order_relaxed);
			ok.store(false, std::memory_order_relaxed);
			notified.store(false, std::memory_order_relaxed);
		}
	};

	// The game's shaders and programs, as the persistent shader-binary cache sees them
	struct shader_info
	{
		uint32_t type = 0;
		std::string source;
		bool host_compiled = false;
		bool deleted = false;
	};
	struct program_info
	{
		std::vector<GLuint> attached;
		std::map<std::string, int32_t> attribs;
		std::vector<std::string> tf_varyings;
		bool tf_set = false;
		uint32_t tf_mode = 0;
	};

	// A frame's readback: pixel buffers in turn, each behind a fence, so a read does not wait for the GPU
	static constexpr int PBOS = 4;
	struct readback
	{
		GLuint fbo = 0, scaled_fbo = 0, scaled_texture = 0, pbo[PBOS] = {};
		GLsync fence[PBOS] = {};
		int next = 0;
		uint32_t bytes = 0;
	};

	spike3_drm &drm;
	display_config cfg;
	spike3_video_frames *video = nullptr;   // the clips' published pictures (cfg.video_frames)
	std::function<void (const std::string &)> log_fn;
	host_api api;
	host_state host;                // ANGLE is loaded and drawing (waits for host_init on first use)
	bool host_libs = false;         // the host's EGL/GLES libraries loaded
	std::thread host_init;
	void *window_surface = nullptr;
	void *display = nullptr, *config = nullptr, *pbuffer = nullptr;
	bool read_bgra = false;         // the host reads pixels back as b,g,r,a (GL_EXT_read_format_bgra)
	bool etc1 = false;              // the host takes ETC1 as it is

	std::map<uint64_t, GLsync> guest_fences;
	uint64_t next_fence = 1;
	struct mapping { uint64_t address, size; intptr_t offset; bool write; };
	std::map<std::pair<uint64_t, GLuint>, mapping> mappings;
	std::map<uint64_t, void *> contexts;   // guest context handle -> host context
	uint64_t next_context = 0x65676c00;
	std::map<uint32_t, binding> bound;     // per guest thread
	binding host_bound;                    // what the host has current
	void *share_root = nullptr;            // every context shares its textures with the first
	void *readback_context = nullptr;      // the frame's own, which reads the flipped picture
	readback rb, rb2;                      // primary / second display readback state
	std::map<uint64_t, GLuint> program;    // guest context -> its program in use (glUseProgram)
	std::set<uint64_t> draw_error;         // contexts owed GL_INVALID_OPERATION for a draw not sent
	std::vector<uint8_t> rgba;             // conversion scratch
	std::vector<uint8_t> scratch, scratch2; // frames read back, when the host gave no storage

	std::map<uint64_t, buffer_object> bos; // guest pointer -> buffer object
	std::map<uint32_t, uint64_t> bo_by_handle, bo_by_fd;
	std::map<uint64_t, uint64_t> devices;  // gbm device -> its drm fd
	std::map<uint64_t, image> images;      // EGLImage handle -> image
	std::map<GLuint, uint64_t> texture_bo; // a texture made a view of a buffer object -> that buffer
	// Textures holding video-picture storage we allocated, with its size: later pictures of the same size
	// replace the pixels with glTexSubImage2D instead of reallocating the texture every frame
	std::map<GLuint, std::pair<uint32_t, uint32_t>> video_textures;
	std::map<uint64_t, GLuint> bound_2d;   // current 2D texture binding of each host context
	std::map<std::pair<uint64_t, GLuint>, shader_info> shaders;
	std::map<std::pair<uint64_t, GLuint>, program_info> programs;
	std::string shader_env, shader_cache_dir;
	uint64_t shader_cache_hits = 0, shader_cache_misses = 0;
	std::mutex log_queue_lock;
	std::vector<std::string> pending_logs;
	uint64_t next_image = 0xdeadbeef0000ull;
	uint32_t next_fd = 0x4000;
	uint64_t next_sync = 0xfee70000ull;
	std::map<uint32_t, uint64_t> strings;  // glGetString name -> guest string
	std::vector<uint64_t> extension_strings;
	std::map<uint64_t, uint64_t> egl_strings;
	uint64_t flips = 0, flips2 = 0, delivered = 0, next_frame_ns = 0;
	std::map<std::string, bool> noted;     // things logged once

	explicit impl(spike3_drm &d) : drm(d) {}

	void note_once(const std::string &key, const std::string &line);
	void log(const std::string &line) const { if (log_fn) log_fn(line); }

	// ---- the host (spike3_hle_gl.cpp)
	bool start_host_loaded();
	void make_current(uint64_t context);
	host_api &gl(call &c);               // the calling thread's context, current on the host
	bool no_program(call &c);
	void *context_for(call &c, uint64_t guest_context);
	void present(uint32_t crtc, uint32_t fb, bool page_flip, uint64_t now_ns);
	void read_frame(const buffer_object &bo, bool secondary, uint64_t now_ns);

	// The extensions the board's driver has, space separated (glGetString and glGetStringi both say them)
	static std::string extension_list();

	// ---- the library tables, each in its own file
	void add_gbm(std::vector<std::pair<std::string, spike3_hle::handler>> &fns);
	void add_egl(std::vector<std::pair<std::string, spike3_hle::handler>> &fns);
	void add_egl_contexts(std::vector<std::pair<std::string, spike3_hle::handler>> &fns);
	void add_gles(std::vector<std::pair<std::string, spike3_hle::handler>> &fns);
	void add_gles_objects(std::vector<std::pair<std::string, spike3_hle::handler>> &fns);
	void add_gles_draw(std::vector<std::pair<std::string, spike3_hle::handler>> &fns);
	void add_gles_queries(std::vector<std::pair<std::string, spike3_hle::handler>> &fns);

	// ---- worker-queued GL log lines, flushed on the owning thread
	void queue_log(const std::string &line);
	void flush_logs();

	// ---- the persistent shader-program cache (spike3_hle_gl_gles.cpp)
	std::string program_cache_key(uint64_t context, GLuint program) const;
	bool load_program_binary(call &c, uint64_t context, GLuint program, host_api &a);
	bool save_program_binary(call &c, uint64_t context, GLuint program, host_api &a);
	void compile_shader_now(call &c, uint64_t context, GLuint shader, host_api &a);
	void prune_shaders(uint64_t context);
	void prune_context(uint64_t context);

	// A guest pointer as a host pointer: guest memory is one host block
	static void *ptr(call &c, uint64_t addr, uint64_t len = 1) { return addr ? c.mem().host(addr, len, false) : nullptr; }
	template <typename T> static T *ptr_as(call &c, uint64_t addr, uint64_t len = sizeof(T)) { return static_cast<T *>(ptr(c, addr, len)); }
};

constexpr uint64_t SPIKE3_EGL_DISPLAY = 0x65676c44, SPIKE3_EGL_CONFIG = 0x65676c43;
constexpr uint32_t SPIKE3_FOURCC_XRGB8888 = 0x34325258; // 'XR24'
