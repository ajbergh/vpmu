// license:BSD-3-Clause

// PinMAME Spike 3 subsystem - the game's libGLESv2, as the host stands in for it (draws, uniforms, queries).
// See spike3_hle_gl.h and spike3_hle_gl_gles.cpp

#include "spike3_gl_impl.h"

using namespace spike3_glhost;

void spike3_gl::impl::add_gles_draw(std::vector<std::pair<std::string, spike3_hle::handler>> &fns)
{
	auto add = [&](const char *name, spike3_hle::handler h) { fns.emplace_back(name, std::move(h)); };

	add("glDisable", [this](call &c) { if (host) gl(c).glDisable(GLenum(c.x(0))); });
	add("glEnable", [this](call &c) { if (host) gl(c).glEnable(GLenum(c.x(0))); });
	add("glDisableVertexAttribArray", [this](call &c) { if (host) gl(c).glDisableVertexAttribArray(GLuint(c.x(0))); });
	add("glEnableVertexAttribArray", [this](call &c) { if (host) gl(c).glEnableVertexAttribArray(GLuint(c.x(0))); });
	add("glFinish", [this](call &c) { if (host) gl(c).glFinish(); });
	add("glFlush", [this](call &c) { if (host) gl(c).glFlush(); });
	add("glIsEnabled", [this](call &c) { c.ret(host ? gl(c).glIsEnabled(GLenum(c.x(0))) : 0); });
	add("glLineWidth", [this](call &c) { if (host) gl(c).glLineWidth(c.vf(0)); });
	add("glScissor", [this](call &c) { if (host) gl(c).glScissor(GLint(c.x(0)), GLint(c.x(1)), GLsizei(c.x(2)), GLsizei(c.x(3))); });
	add("glViewport", [this](call &c) { if (host) gl(c).glViewport(GLint(c.x(0)), GLint(c.x(1)), GLsizei(c.x(2)), GLsizei(c.x(3))); });
	add("glUseProgram", [this](call &c) {
		if (!host) return;
		gl(c).glUseProgram(GLuint(c.x(0)));
		program[host_bound.context] = GLuint(c.x(0));
	});

	// ---- draws: with client-side arrays at guest addresses, which are host pointers here
	add("glDrawArrays", [this](call &c) {
		if (!host) return;
		host_api &a = gl(c);
		if (no_program(c)) return;
		a.glDrawArrays(GLenum(c.x(0)), GLint(c.x(1)), GLsizei(c.x(2)));
	});
	// indices: an offset into the bound element buffer, or the game's own memory
	auto indices = [](call &c, host_api &a, uint64_t p) -> const void * {
		GLint ebo = 0;
		a.glGetIntegerv(GL_ELEMENT_ARRAY_BUFFER_BINDING, &ebo);
		return ebo ? reinterpret_cast<const void *>(uintptr_t(p)) : ptr(c, p);
	};
	add("glDrawElements", [this, indices](call &c) {
		if (!host) return;
		host_api &a = gl(c);
		if (no_program(c)) return;
		a.glDrawElements(GLenum(c.x(0)), GLsizei(c.x(1)), GLenum(c.x(2)), indices(c, a, c.x(3)));
	});
	add("glDrawRangeElements", [this, indices](call &c) {
		// (mode, start, end, count, type, indices)
		if (!host) return;
		host_api &a = gl(c);
		if (no_program(c)) return;
		a.glDrawRangeElements(GLenum(c.x(0)), GLuint(c.x(1)), GLuint(c.x(2)), GLsizei(c.x(3)), GLenum(c.x(4)), indices(c, a, c.x(5)));
	});
	add("glVertexAttribPointer", [this](call &c) {
		// (index, size, type, normalized, stride, pointer): an offset into the bound buffer, or the game's own memory
		if (!host) return;
		host_api &a = gl(c);
		GLint vbo = 0;
		a.glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &vbo);
		const uint64_t p = c.x(5);
		a.glVertexAttribPointer(GLuint(c.x(0)), GLint(c.x(1)), GLenum(c.x(2)), GLboolean(c.x(3)), GLsizei(c.x(4)),
			vbo ? reinterpret_cast<const void *>(uintptr_t(p)) : ptr(c, p));
	});

	// ---- uniforms
	add("glUniform1f", [this](call &c) { if (host) gl(c).glUniform1f(GLint(c.x(0)), c.vf(0)); });
	add("glUniform1i", [this](call &c) { if (host) gl(c).glUniform1i(GLint(c.x(0)), GLint(c.x(1))); });
	add("glUniform2f", [this](call &c) { if (host) gl(c).glUniform2f(GLint(c.x(0)), c.vf(0), c.vf(1)); });
	add("glUniform3f", [this](call &c) { if (host) gl(c).glUniform3f(GLint(c.x(0)), c.vf(0), c.vf(1), c.vf(2)); });
	add("glUniform4f", [this](call &c) { if (host) gl(c).glUniform4f(GLint(c.x(0)), c.vf(0), c.vf(1), c.vf(2), c.vf(3)); });
	add("glUniform4fv", [this](call &c) { if (host) gl(c).glUniform4fv(GLint(c.x(0)), GLsizei(c.x(1)), ptr_as<const GLfloat>(c, c.x(2), 16 * c.x(1))); });
	add("glUniformMatrix4fv", [this](call &c) {
		if (host) gl(c).glUniformMatrix4fv(GLint(c.x(0)), GLsizei(c.x(1)), GLboolean(c.x(2)), ptr_as<const GLfloat>(c, c.x(3), 64 * c.x(1)));
	});
	add("glShaderSource", [this](call &c) {
		// (shader, count, const char *const *strings, const GLint *lengths): the strings are 64-bit guest
		// pointers. The board's shaders sample the video's dma-buf pictures through `samplerExternalOES`
		// (GL_OES_EGL_image_external); here such a texture is a plain 2D one (spike3_hle_gl_image.cpp
		// uploads its pixels as RGBA), so the sampler is handed on as `sampler2D`
		if (!host) return;
		const uint64_t count = c.x(1);
		std::vector<std::string> storage;
		std::vector<const char *> strings;
		storage.reserve(size_t(count));
		strings.reserve(size_t(count));
		static const std::string EXTERNAL = "samplerExternalOES", PLAIN = "sampler2D";
		for (uint64_t i = 0; i < count; i++) {
			uint64_t p = 0;
			c.mem().get(c.x(2) + 8 * i, p);
			const char *s = p ? static_cast<const char *>(ptr(c, p)) : nullptr;
			if (!s) { storage.emplace_back(); strings.push_back(""); continue; }
			std::string text(s);
			for (size_t at = 0; (at = text.find(EXTERNAL, at)) != std::string::npos; at += PLAIN.size()) text.replace(at, EXTERNAL.size(), PLAIN);
			storage.push_back(std::move(text));
		}
		for (size_t i = 0; i < storage.size(); i++) strings.push_back(storage[i].c_str());
		gl(c).glShaderSource(GLuint(c.x(0)), GLsizei(count), strings.data(), ptr_as<const GLint>(c, c.x(3), 4 * count));
	});
	add_gles_queries(fns);
}
