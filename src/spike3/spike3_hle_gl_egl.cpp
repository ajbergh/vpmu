// license:BSD-3-Clause

// PinMAME Spike 3 subsystem - the game's libEGL, as the host stands in for it. See spike3_hle_gl.h
//
// EGL is one display and one config and, under the game's threads, the contexts it makes current. The game
// has no window surface: it makes its contexts current on no surface, makes a buffer object an EGLImage
// (eglCreateImageKHR), a texture of that (glEGLImageTargetTexture2DOES), draws into it through a framebuffer
// object, and flips with KMS.

#include "spike3_gl_impl.h"

#include <cstring>

using namespace spike3_glhost;

namespace {

constexpr uint32_t EGL_NATIVE_VISUAL_ID = 0x302E, EGL_LINUX_DMA_BUF_EXT = 0x3270, EGL_NATIVE_PIXMAP_KHR = 0x30B0;
constexpr uint32_t EGL_GBM_BUFFER_MESA = 0x31D7;
constexpr uint32_t EGL_LINUX_DRM_FOURCC_EXT = 0x3271, EGL_DMA_BUF_PLANE0_FD_EXT = 0x3272;
constexpr uint32_t EGL_CONDITION_SATISFIED_KHR = 0x30F6;

const char *const EGL_CLIENT_EXTENSIONS = "EGL_EXT_client_extensions EGL_EXT_platform_base EGL_KHR_platform_gbm EGL_MESA_platform_gbm";
const char *const EGL_DISPLAY_EXTENSIONS = "EGL_ANDROID_blob_cache EGL_EXT_buffer_age EGL_EXT_image_dma_buf_import "
	"EGL_EXT_image_dma_buf_import_modifiers EGL_KHR_config_attribs EGL_KHR_create_context EGL_KHR_fence_sync "
	"EGL_KHR_get_all_proc_addresses EGL_KHR_gl_renderbuffer_image EGL_KHR_gl_texture_2D_image EGL_KHR_image "
	"EGL_KHR_image_base EGL_KHR_no_config_context EGL_KHR_reusable_sync EGL_KHR_surfaceless_context "
	"EGL_KHR_wait_sync EGL_MESA_configless_context";

} // anonymous namespace

void spike3_gl::impl::add_egl(std::vector<std::pair<std::string, spike3_hle::handler>> &fns)
{
	auto add = [&](const char *name, spike3_hle::handler h) { fns.emplace_back(name, std::move(h)); };
	auto the_display = [](call &c) { c.ret(SPIKE3_EGL_DISPLAY); };
	add("eglGetDisplay", the_display);
	add("eglGetPlatformDisplay", the_display);
	add("eglGetPlatformDisplayEXT", the_display);
	add("eglInitialize", [](call &c) {
		if (c.x(1)) c.mem().put<int32_t>(c.x(1), 1);
		if (c.x(2)) c.mem().put<int32_t>(c.x(2), 5);
		c.ret(EGL_TRUE);
	});
	add("eglTerminate", [](call &c) { c.ret(EGL_TRUE); });
	add("eglBindAPI", [](call &c) { c.ret(EGL_TRUE); });
	add("eglGetError", [](call &c) { c.ret(EGL_SUCCESS); });
	add("eglReleaseThread", [this](call &c) { bound.erase(c.tid()); c.ret(EGL_TRUE); });
	add("eglGetConfigs", [](call &c) {
		// (display, EGLConfig *configs, config_size, EGLint *num)
		if (c.x(3)) c.mem().put<int32_t>(c.x(3), 1);
		if (c.x(1) && int32_t(c.x(2)) > 0) c.mem().put<uint64_t>(c.x(1), SPIKE3_EGL_CONFIG);
		c.ret(EGL_TRUE);
	});
	add("eglChooseConfig", [](call &c) {
		// (display, attributes, EGLConfig *configs, config_size, EGLint *num)
		if (c.x(4)) c.mem().put<int32_t>(c.x(4), 1);
		if (c.x(2) && int32_t(c.x(3)) > 0) c.mem().put<uint64_t>(c.x(2), SPIKE3_EGL_CONFIG);
		c.ret(EGL_TRUE);
	});
	add("eglGetConfigAttrib", [](call &c) {
		// (display, config, attribute, EGLint *value). EGL_NATIVE_VISUAL_ID is the fourcc the game gives drmModeAddFB
		if (!c.x(3)) { c.ret(0); return; }
		int32_t v = 0;
		switch (uint32_t(c.x(2))) {
		case 0x3020: v = 32; break;                                      // EGL_BUFFER_SIZE
		case 0x3021: case 0x3022: case 0x3023: case 0x3024: v = 8; break; // alpha, blue, green, red
		case 0x3027: v = EGL_NONE; break;                                // EGL_CONFIG_CAVEAT
		case 0x3028: v = 1; break;                                       // EGL_CONFIG_ID
		case EGL_NATIVE_VISUAL_ID: v = int32_t(SPIKE3_FOURCC_XRGB8888); break;
		case 0x3033: v = 0x0004; break;                                  // EGL_SURFACE_TYPE: window
		case 0x3040: case 0x3042: v = 0x0040 | 0x0004; break;            // renderable, conformant: ES 3, ES 2
		case 0x3050: v = 0x0040; break;
		default: break;
		}
		c.mem().put<int32_t>(c.x(3), v);
		c.ret(EGL_TRUE);
	});
	add("eglQueryString", [this](call &c) {
		const uint32_t name = uint32_t(c.x(1));
		const uint64_t key = (c.x(0) ? 0x10000ull : 0) | name;
		auto it = egl_strings.find(key);
		if (it == egl_strings.end()) {
			const char *s = name == 0x3053 ? "1.5" : name == 0x3054 ? "Mesa Project" : name == 0x308D ? "OpenGL_ES"
				: name == 0x3055 ? (c.x(0) ? EGL_DISPLAY_EXTENSIONS : EGL_CLIENT_EXTENSIONS) : "";
			it = egl_strings.emplace(key, c.hle().alloc_string(s)).first;
		}
		c.ret(it->second);
	});
	add("eglGetProcAddress", [](call &c) {
		const std::string name = c.str(0);
		const uint64_t addr = c.hle().address_of(name);
		if (!addr) c.hle().log("hle: eglGetProcAddress(\"" + name + "\") - not provided");
		c.ret(addr);
	});
	add_egl_contexts(fns);
}
