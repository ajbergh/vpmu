// license:BSD-3-Clause

// PinMAME Spike 3 subsystem - the game's libGLESv2, as the host stands in for it (state, buffers, shaders,
// strings). See spike3_hle_gl.h. Textures, draws and uniforms are in spike3_hle_gl_draw.cpp.
//
// The game's calls go to ANGLE as they are: the object names are ANGLE's, and a pointer into guest memory is
// a host pointer into the guest's address space, so client-side vertex arrays and indices work as they do
// on the board. Arguments are 64-bit registers here (call::x), floats in the vector registers (call::vf).

#include "spike3_gl_impl.h"

#include <algorithm>

using namespace spike3_glhost;

namespace {

// The extensions the board's driver (Mesa's V3D) has that the game reads: GL_OES_EGL_image_external,
// GL_EXT_texture_compression_s3tc, GL_EXT_texture_format_BGRA8888 and the ES 3 set
const char *const EXTENSIONS =
	"GL_OES_EGL_image GL_OES_EGL_image_external GL_OES_EGL_image_external_essl3 GL_OES_texture_float "
	"GL_OES_texture_half_float GL_OES_vertex_array_object GL_OES_mapbuffer GL_OES_element_index_uint "
	"GL_OES_texture_npot GL_OES_rgb8_rgba8 GL_OES_depth24 GL_OES_packed_depth_stencil "
	"GL_EXT_texture_format_BGRA8888 GL_EXT_texture_compression_s3tc GL_EXT_discard_framebuffer "
	"GL_EXT_color_buffer_float GL_EXT_blend_minmax GL_EXT_read_format_bgra";

} // anonymous namespace

std::string spike3_gl::impl::extension_list() { return EXTENSIONS; }

void spike3_gl::impl::add_gles(std::vector<std::pair<std::string, spike3_hle::handler>> &fns)
{
	auto add = [&](const char *name, spike3_hle::handler h) { fns.emplace_back(name, std::move(h)); };

	add("glGetString", [this](call &c) {
		const uint32_t name = uint32_t(c.x(0));
		auto it = strings.find(name);
		if (it == strings.end()) {
			const char *s = name == GL_VENDOR ? "Broadcom"
				: name == GL_RENDERER ? "V3D 4.2"
				: name == GL_VERSION ? "OpenGL ES 3.1 Mesa 23.1"
				: name == GL_SHADING_LANGUAGE_VERSION ? "OpenGL ES GLSL ES 3.10"
				: name == GL_EXTENSIONS ? EXTENSIONS : "";
			it = strings.emplace(name, c.hle().alloc_string(s)).first;
		}
		c.ret(it->second);
	});
	add("glActiveTexture", [this](call &c) { if (host) gl(c).glActiveTexture(GLenum(c.x(0))); });
	add("glAttachShader", [this](call &c) { if (host) gl(c).glAttachShader(GLuint(c.x(0)), GLuint(c.x(1))); });
	add("glBindAttribLocation", [this](call &c) { if (host) gl(c).glBindAttribLocation(GLuint(c.x(0)), GLuint(c.x(1)), c.str(2).c_str()); });
	add("glBindBuffer", [this](call &c) { if (host) gl(c).glBindBuffer(GLenum(c.x(0)), GLuint(c.x(1))); });
	add("glBindFramebuffer", [this](call &c) { if (host) gl(c).glBindFramebuffer(GLenum(c.x(0)), GLuint(c.x(1))); });
	add("glBindVertexArray", [this](call &c) { if (host) gl(c).glBindVertexArray(GLuint(c.x(0))); });
	add("glBlendEquation", [this](call &c) { if (host) gl(c).glBlendEquation(GLenum(c.x(0))); });
	add("glBlendEquationSeparate", [this](call &c) { if (host) gl(c).glBlendEquationSeparate(GLenum(c.x(0)), GLenum(c.x(1))); });
	add("glBlendFunc", [this](call &c) { if (host) gl(c).glBlendFunc(GLenum(c.x(0)), GLenum(c.x(1))); });
	add("glBlendFuncSeparate", [this](call &c) { if (host) gl(c).glBlendFuncSeparate(GLenum(c.x(0)), GLenum(c.x(1)), GLenum(c.x(2)), GLenum(c.x(3))); });
	add("glBufferData", [this](call &c) {
		// (target, size, data, usage)
		if (!host) return;
		const uint64_t size = c.x(1);
		gl(c).glBufferData(GLenum(c.x(0)), GLsizeiptr(size), c.x(2) ? ptr(c, c.x(2), size) : nullptr, GLenum(c.x(3)));
	});
	add("glBufferSubData", [this](call &c) {
		// (target, offset, size, data)
		if (!host) return;
		gl(c).glBufferSubData(GLenum(c.x(0)), GLintptr(c.x(1)), GLsizeiptr(c.x(2)), ptr(c, c.x(3), c.x(2)));
	});
	add("glCheckFramebufferStatus", [this](call &c) { c.ret(host ? gl(c).glCheckFramebufferStatus(GLenum(c.x(0))) : 0x8CD5); });
	add("glClear", [this](call &c) { if (host) gl(c).glClear(GLbitfield(c.x(0))); });
	add("glClearColor", [this](call &c) { if (host) gl(c).glClearColor(c.vf(0), c.vf(1), c.vf(2), c.vf(3)); });
	add("glCompileShader", [this](call &c) {
		if (!host) return;
		host_api &a = gl(c);
		const GLuint shader = GLuint(c.x(0));
		a.glCompileShader(shader);
		GLint ok = 0;
		a.glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
		if (ok) return;
		char text[2048] = {};
		GLsizei n = 0;
		a.glGetShaderInfoLog(shader, sizeof(text) - 1, &n, text);
		std::string src(8192, '\0');
		GLsizei m = 0;
		a.glGetShaderSource(shader, GLsizei(src.size()), &m, src.data());
		src.resize(size_t(std::max<GLsizei>(m, 0)));
		note_once("shader" + std::to_string(shader), "gl: shader " + std::to_string(shader) + " does not compile: " + text + "\n--- source:\n" + src + "\n---");
	});
	add("glLinkProgram", [this](call &c) {
		if (!host) return;
		host_api &a = gl(c);
		const GLuint p = GLuint(c.x(0));
		a.glLinkProgram(p);
		GLint ok = 0;
		a.glGetProgramiv(p, GL_LINK_STATUS, &ok);
		if (ok) return;
		char text[2048] = {};
		GLsizei n = 0;
		a.glGetProgramInfoLog(p, sizeof(text) - 1, &n, text);
		note_once("program" + std::to_string(p), "gl: program " + std::to_string(p) + " does not link: " + text);
	});
	add_gles_objects(fns);
}
