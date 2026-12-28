// license:BSD-3-Clause

// PinMAME Spike 3 subsystem - the game's libGLESv2, as the host stands in for it (queries, strings' counts).
// See spike3_hle_gl.h and spike3_hle_gl_gles.cpp

#include "spike3_gl_impl.h"

#include <algorithm>

using namespace spike3_glhost;

void spike3_gl::impl::add_gles_queries(std::vector<std::pair<std::string, spike3_hle::handler>> &fns)
{
	auto add = [&](const char *name, spike3_hle::handler h) { fns.emplace_back(name, std::move(h)); };

	add("glGetStringi", [this](call &c) {
		// (name, index): the extensions one by one, from the same list glGetString gives
		if (GLenum(c.x(0)) != GL_EXTENSIONS) { c.ret(0); return; }
		if (extension_strings.empty()) {
			const std::string text = extension_list();
			size_t at = 0;
			while (at < text.size()) {
				size_t sp = text.find(' ', at);
				if (sp == std::string::npos) sp = text.size();
				if (sp > at) extension_strings.push_back(c.hle().alloc_string(text.substr(at, sp - at)));
				at = sp + 1;
			}
		}
		c.ret(c.x(1) < extension_strings.size() ? extension_strings[size_t(c.x(1))] : 0);
	});
	add("glGetAttribLocation", [this](call &c) { c.ret(host ? uint32_t(gl(c).glGetAttribLocation(GLuint(c.x(0)), c.str(1).c_str())) : 0); });
	add("glGetUniformLocation", [this](call &c) { c.ret(host ? uint32_t(gl(c).glGetUniformLocation(GLuint(c.x(0)), c.str(1).c_str())) : 0); });
	add("glGetBooleanv", [this](call &c) { if (host) gl(c).glGetBooleanv(GLenum(c.x(0)), ptr_as<GLboolean>(c, c.x(1))); });
	add("glGetError", [this](call &c) {
		if (!host) { c.ret(0); return; }
		host_api &a = gl(c);
		if (draw_error.erase(host_bound.context)) { c.ret(GL_INVALID_OPERATION); return; } // a draw not sent is owed its error
		c.ret(a.glGetError());
	});
	add("glGetIntegerv", [this](call &c) {
		// the host's limits and state; the board's own where they differ
		const GLenum name = GLenum(c.x(0));
		GLint *out = ptr_as<GLint>(c, c.x(1), 16);
		if (!out) return;
		if (name == GL_NUM_EXTENSIONS) {
			const std::string text = extension_list();
			*out = text.empty() ? 0 : GLint(1 + std::count(text.begin(), text.end(), ' '));
			return;
		}
		if (host) gl(c).glGetIntegerv(name, out); else *out = 0;
	});
	add("glGetProgramInfoLog", [this](call &c) { if (host) gl(c).glGetProgramInfoLog(GLuint(c.x(0)), GLsizei(c.x(1)), ptr_as<GLsizei>(c, c.x(2)), ptr_as<char>(c, c.x(3), c.x(1))); });
	add("glGetProgramiv", [this](call &c) { if (host) gl(c).glGetProgramiv(GLuint(c.x(0)), GLenum(c.x(1)), ptr_as<GLint>(c, c.x(2))); });
	add("glGetShaderInfoLog", [this](call &c) {
		if (!host) return;
		host_api &a = gl(c);
		const GLuint shader = GLuint(c.x(0));
		auto it = shaders.find({ host_bound.context, shader });
		if (it != shaders.end() && !it->second.host_compiled && !it->second.source.empty())
			compile_shader_now(c, host_bound.context, shader, a);
		a.glGetShaderInfoLog(shader, GLsizei(c.x(1)), ptr_as<GLsizei>(c, c.x(2)), ptr_as<char>(c, c.x(3), c.x(1)));
	});
	add("glGetShaderiv", [this](call &c) {
		if (!host) return;
		host_api &a = gl(c);
		const GLuint shader = GLuint(c.x(0));
		const GLenum pname = GLenum(c.x(1));
		GLint *out = ptr_as<GLint>(c, c.x(2));
		if (pname == GL_COMPILE_STATUS || pname == 0x8B84 /* GL_INFO_LOG_LENGTH */) {
			auto it = shaders.find({ host_bound.context, shader });
			if (it != shaders.end() && !it->second.host_compiled)
				compile_shader_now(c, host_bound.context, shader, a);
		}
		a.glGetShaderiv(shader, pname, out);
	});
	add("glReadPixels", [this](call &c) {
		// (x, y, width, height, format, type, pixels)
		if (host) gl(c).glReadPixels(GLint(c.x(0)), GLint(c.x(1)), GLsizei(c.x(2)), GLsizei(c.x(3)), GLenum(c.x(4)), GLenum(c.x(5)), ptr(c, c.x(6)));
	});
}
