// license:BSD-3-Clause

// PinMAME Spike 3 subsystem - the game's EGL contexts and EGLImages, as the host stands in for them. See
// spike3_hle_gl.h
//
// A context is a host context that shares its textures with every other (a buffer's texture is made in one
// context and drawn into by another, and the host reads it in its own). An EGLImage is a record of the buffer
// object it was made from (the game names it by the dma-buf descriptor gbm_bo_get_fd gave); the texture the
// game makes of it with glEGLImageTargetTexture2DOES is where the buffer's picture lives. A descriptor that is
// no buffer's is a video frame: the decoder is not here yet, so its texture is storage only.

#include "spike3_gl_impl.h"

using namespace spike3_glhost;

namespace {

constexpr uint32_t EGL_LINUX_DMA_BUF_EXT = 0x3270, EGL_NATIVE_PIXMAP_KHR = 0x30B0, EGL_GBM_BUFFER_MESA = 0x31D7;
constexpr uint32_t EGL_LINUX_DRM_FOURCC_EXT = 0x3271, EGL_DMA_BUF_PLANE0_FD_EXT = 0x3272;
constexpr uint32_t EGL_CONDITION_SATISFIED_KHR = 0x30F6;

} // anonymous namespace

void spike3_gl::impl::add_egl_contexts(std::vector<std::pair<std::string, spike3_hle::handler>> &fns)
{
	auto add = [&](const char *name, spike3_hle::handler h) { fns.emplace_back(name, std::move(h)); };
	add("eglCreateContext", [this](call &c) {
		// (display, config, share_context, attributes): an OpenGL ES 3.1 context on the host (3.0 where the host
		// has no more), sharing its textures with the first
		if (!host) { c.ret(next_context += 0x10); return; }
		const EGLint attrs[] = { EGL_CONTEXT_MAJOR_VERSION, 3, EGL_CONTEXT_MINOR_VERSION, 1, EGL_NONE };
		void *x = api.eglCreateContext(display, config, share_root, attrs);
		if (!x) { const EGLint a3[] = { EGL_CONTEXT_MAJOR_VERSION, 3, EGL_CONTEXT_MINOR_VERSION, 0, EGL_NONE }; x = api.eglCreateContext(display, config, share_root, a3); }
		if (!x) { log("gl: a context could not be made"); c.ret(0); return; }
		const uint64_t handle = next_context += 0x10;
		contexts[handle] = x;
		c.ret(handle);
	});
	add("eglDestroyContext", [this](call &c) {
		if (!host) { c.ret(EGL_TRUE); return; }
		auto it = contexts.find(c.x(1));
		if (it != contexts.end() && host_bound.context != c.x(1)) {
			api.eglDestroyContext(display, it->second);
			contexts.erase(it);
			program.erase(c.x(1));
			prune_context(c.x(1));
		}
		c.ret(EGL_TRUE);
	});
	add("eglDestroySurface", [](call &c) { c.ret(EGL_TRUE); });
	add("eglMakeCurrent", [this](call &c) {
		// (display, draw, read, context), for the calling thread: the game draws into framebuffer objects, on no surface
		bound[c.tid()] = { c.x(3) };
		if (host) make_current(c.x(3));
		c.ret(EGL_TRUE);
	});

	// ---- EGLImage and the fence sync: the extensions the game takes by name
	add("eglCreateImageKHR", [this](call &c) {
		// (display, context, target, buffer, attributes)
		const uint32_t target = uint32_t(c.x(2));
		image img;
		if (c.x(4)) {
			for (int i = 0; i < 64; i++) {
				int32_t pair[2];
				if (!c.mem().read(c.x(4) + 8ull * i, pair, 8) || pair[0] == EGL_NONE) break;
				if (pair[0] == EGL_WIDTH) img.width = uint32_t(pair[1]);
				else if (pair[0] == EGL_HEIGHT) img.height = uint32_t(pair[1]);
				else if (uint32_t(pair[0]) == EGL_DMA_BUF_PLANE0_FD_EXT) img.plane_fd = uint32_t(pair[1]);
				else if (uint32_t(pair[0]) == EGL_LINUX_DRM_FOURCC_EXT) img.fourcc = uint32_t(pair[1]);
			}
		}
		if (target == EGL_LINUX_DMA_BUF_EXT) {
			auto f = bo_by_fd.find(img.plane_fd);
			if (f != bo_by_fd.end()) img.bo = f->second;
		} else if (target == EGL_NATIVE_PIXMAP_KHR || target == EGL_GBM_BUFFER_MESA) {
			if (bos.count(c.x(3))) img.bo = c.x(3);
		}
		if (img.bo) {
			const buffer_object &bo = bos[img.bo];
			if (!img.width) img.width = bo.width;
			if (!img.height) img.height = bo.height;
		} else if (img.plane_fd && video && (img.video = video->find(img.plane_fd))) {
			// a decoded clip's picture (spike3_hle_video.h): the descriptor's fd is its sentinel number
			if (!img.width) img.width = img.video->width;
			if (!img.height) img.height = img.video->height;
		} else {
			note_once("image-video", "gl: an EGLImage of a descriptor that is no buffer object's and no video picture's: " + std::to_string(img.width) + "x" + std::to_string(img.height));
		}
		const uint64_t handle = next_image += 8; // monotonic: the game skips a rebind of the image it bound last
		images[handle] = img;
		c.ret(handle);
	});
	add("eglDestroyImageKHR", [this](call &c) { images.erase(c.x(1)); c.ret(EGL_TRUE); });
	add("eglCreateSyncKHR", [this](call &c) { c.ret(++next_sync); });
	add("eglDestroySyncKHR", [](call &c) { c.ret(EGL_TRUE); });
	add("eglClientWaitSyncKHR", [](call &c) { c.ret(EGL_CONDITION_SATISFIED_KHR); });
	add("eglWaitSyncKHR", [](call &c) { c.ret(EGL_TRUE); });

	// glEGLImageTargetTexture2DOES(target, image): the bound texture becomes the image. Given storage of the
	// image's size now, which a framebuffer object may draw into; the buffer object remembers the texture, which
	// is what a flip reads
	add("glEGLImageTargetTexture2DOES", [this](call &c) {
		auto it = images.find(c.x(1));
		if (it == images.end()) { note_once("image-unknown", "gl: glEGLImageTargetTexture2DOES of an image that is not there: a no-op"); return; }
		const image &img = it->second;
		if (!host) return;
		host_api &a = gl(c);
		GLint tex = 0;
		a.glGetIntegerv(GL_TEXTURE_BINDING_2D, &tex);
		GLint unpack = 0;
		a.glGetIntegerv(GL_PIXEL_UNPACK_BUFFER_BINDING, &unpack);
		if (unpack) a.glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
		// a video picture's pixels go up as they are (RGBA, DRM fourcc ABGR8888); a buffer object's
		// texture is the game's to draw into
		const void *pixels = img.video ? static_cast<const void *>(img.video->pixels.data()) : nullptr;
		if (img.video && tex) {
			auto prev = video_textures.find(GLuint(tex));
			if (prev != video_textures.end() && prev->second.first == img.width && prev->second.second == img.height) {
				// the same texture and size as the last picture: replace its pixels, keep the storage
				a.glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, GLsizei(img.width), GLsizei(img.height), GL_RGBA, GL_UNSIGNED_BYTE, pixels);
				if (unpack) a.glBindBuffer(GL_PIXEL_UNPACK_BUFFER, GLuint(unpack));
				note_once("video-upload", "gl: a decoded video picture (" + std::to_string(img.width) + "x" + std::to_string(img.height) + ") uploaded to a texture");
				return;
			}
		}
		a.glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, GLsizei(img.width), GLsizei(img.height), 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
		if (tex) {
			if (img.video) video_textures[GLuint(tex)] = { img.width, img.height };
			else video_textures.erase(GLuint(tex));
		}
		if (img.video) note_once("video-upload", "gl: a decoded video picture (" + std::to_string(img.width) + "x" + std::to_string(img.height) + ") uploaded to a texture");
		if (unpack) a.glBindBuffer(GL_PIXEL_UNPACK_BUFFER, GLuint(unpack));
		if (img.bo) bos[img.bo].texture = GLuint(tex);
	});
}
