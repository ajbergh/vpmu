// license:BSD-3-Clause

// PinMAME Spike 3 subsystem - the game's libGLESv2, as the host stands in for it (draws, uniforms, queries).
// See spike3_hle_gl.h and spike3_hle_gl_gles.cpp

#include "spike3_gl_impl.h"

#include <algorithm>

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
	// GLES 3 imports used by Pokemon LE 0.87.0. Arguments after x7 come from the guest stack.
	add("glBeginTransformFeedback", [this](call &c) { if (host) gl(c).glBeginTransformFeedback(GLenum(c.arg(0))); });
	add("glBindBufferBase", [this](call &c) { if (host) gl(c).glBindBufferBase(GLenum(c.arg(0)), GLuint(c.arg(1)), GLuint(c.arg(2))); });
	add("glBindBufferRange", [this](call &c) { if (host) gl(c).glBindBufferRange(GLenum(c.arg(0)), GLuint(c.arg(1)), GLuint(c.arg(2)), GLintptr(c.arg(3)), GLsizeiptr(c.arg(4))); });
	add("glBindRenderbuffer", [this](call &c) { if (host) gl(c).glBindRenderbuffer(GLenum(c.arg(0)), GLuint(c.arg(1))); });
	add("glBlendColor", [this](call &c) { if (host) gl(c).glBlendColor(c.vf(0), c.vf(1), c.vf(2), c.vf(3)); });
	add("glBlitFramebuffer", [this](call &c) { if (host) gl(c).glBlitFramebuffer(GLint(c.arg(0)), GLint(c.arg(1)), GLint(c.arg(2)), GLint(c.arg(3)), GLint(c.arg(4)), GLint(c.arg(5)), GLint(c.arg(6)), GLint(c.arg(7)), GLbitfield(c.arg(8)), GLenum(c.arg(9))); });
	add("glClearBufferfv", [this](call &c) { if (host) gl(c).glClearBufferfv(GLenum(c.arg(0)), GLint(c.arg(1)), ptr_as<const GLfloat>(c, c.arg(2))); });
	add("glClearDepthf", [this](call &c) { if (host) gl(c).glClearDepthf(c.vf(0)); });
	add("glColorMask", [this](call &c) { if (host) gl(c).glColorMask(GLboolean(c.arg(0)), GLboolean(c.arg(1)), GLboolean(c.arg(2)), GLboolean(c.arg(3))); });
	add("glCompressedTexImage3D", [this](call &c) { if (host) gl(c).glCompressedTexImage3D(GLenum(c.arg(0)), GLint(c.arg(1)), GLenum(c.arg(2)), GLsizei(c.arg(3)), GLsizei(c.arg(4)), GLsizei(c.arg(5)), GLint(c.arg(6)), GLsizei(c.arg(7)), ptr(c, c.arg(8))); });
	add("glCompressedTexSubImage3D", [this](call &c) { if (host) gl(c).glCompressedTexSubImage3D(GLenum(c.arg(0)), GLint(c.arg(1)), GLint(c.arg(2)), GLint(c.arg(3)), GLint(c.arg(4)), GLsizei(c.arg(5)), GLsizei(c.arg(6)), GLsizei(c.arg(7)), GLenum(c.arg(8)), GLsizei(c.arg(9)), ptr(c, c.arg(10))); });
	add("glCopyBufferSubData", [this](call &c) { if (host) gl(c).glCopyBufferSubData(GLenum(c.arg(0)), GLenum(c.arg(1)), GLintptr(c.arg(2)), GLintptr(c.arg(3)), GLsizeiptr(c.arg(4))); });
	add("glCullFace", [this](call &c) { if (host) gl(c).glCullFace(GLenum(c.arg(0))); });
	add("glDeleteQueries", [this](call &c) { if (host) gl(c).glDeleteQueries(GLsizei(c.arg(0)), ptr_as<const GLuint>(c, c.arg(1), c.x(0) * 4)); });
	add("glDeleteRenderbuffers", [this](call &c) { if (host) gl(c).glDeleteRenderbuffers(GLsizei(c.arg(0)), ptr_as<const GLuint>(c, c.arg(1), c.x(0) * 4)); });
	add("glDepthFunc", [this](call &c) { if (host) gl(c).glDepthFunc(GLenum(c.arg(0))); });
	add("glDepthMask", [this](call &c) { if (host) gl(c).glDepthMask(GLboolean(c.arg(0))); });
	add("glDrawArraysInstanced", [this](call &c) {
		if (!host) return;
		auto &a = gl(c);
		if (no_program(c)) return;
		a.glDrawArraysInstanced(GLenum(c.arg(0)), GLint(c.arg(1)), GLsizei(c.arg(2)), GLsizei(c.arg(3)));
	});
	add("glDrawBuffers", [this](call &c) { if (host) gl(c).glDrawBuffers(GLsizei(c.arg(0)), ptr_as<const GLenum>(c, c.arg(1), c.x(0) * 4)); });
	add("glDrawElementsInstanced", [this, indices](call &c) {
		if (!host) return;
		auto &a = gl(c);
		if (no_program(c)) return;
		a.glDrawElementsInstanced(GLenum(c.arg(0)), GLsizei(c.arg(1)), GLenum(c.arg(2)), indices(c, a, c.x(3)), GLsizei(c.arg(4)));
	});
	add("glEndTransformFeedback", [this](call &c) { if (host) gl(c).glEndTransformFeedback(); });
	add("glFramebufferRenderbuffer", [this](call &c) { if (host) gl(c).glFramebufferRenderbuffer(GLenum(c.arg(0)), GLenum(c.arg(1)), GLenum(c.arg(2)), GLuint(c.arg(3))); });
	add("glFramebufferTextureLayer", [this](call &c) { if (host) gl(c).glFramebufferTextureLayer(GLenum(c.arg(0)), GLenum(c.arg(1)), GLuint(c.arg(2)), GLint(c.arg(3)), GLint(c.arg(4))); });
	add("glFrontFace", [this](call &c) { if (host) gl(c).glFrontFace(GLenum(c.arg(0))); });
	add("glGenQueries", [this](call &c) { if (host) gl(c).glGenQueries(GLsizei(c.arg(0)), ptr_as<GLuint>(c, c.arg(1), c.x(0) * 4)); });
	add("glGenRenderbuffers", [this](call &c) { if (host) gl(c).glGenRenderbuffers(GLsizei(c.arg(0)), ptr_as<GLuint>(c, c.arg(1), c.x(0) * 4)); });
	add("glGenerateMipmap", [this](call &c) { if (host) gl(c).glGenerateMipmap(GLenum(c.arg(0))); });
	add("glGetFloatv", [this](call &c) { if (host) gl(c).glGetFloatv(GLenum(c.arg(0)), ptr_as<GLfloat>(c, c.arg(1))); });
	add("glGetInteger64v", [this](call &c) { if (host) gl(c).glGetInteger64v(GLenum(c.arg(0)), ptr_as<int64_t>(c, c.arg(1))); });
	add("glGetProgramBinary", [this](call &c) { if (host) gl(c).glGetProgramBinary(GLuint(c.arg(0)), GLsizei(c.arg(1)), ptr_as<GLsizei>(c, c.arg(2)), ptr_as<GLenum>(c, c.arg(3)), ptr(c, c.arg(4))); });
	add("glGetUniformBlockIndex", [this](call &c) { c.ret(host ? gl(c).glGetUniformBlockIndex(GLuint(c.arg(0)), c.str(1).c_str()) : 0xffffffffu); });
	add("glPixelStorei", [this](call &c) { if (host) gl(c).glPixelStorei(GLenum(c.arg(0)), GLint(c.arg(1))); });
	add("glProgramBinary", [this](call &c) { if (host) gl(c).glProgramBinary(GLuint(c.arg(0)), GLenum(c.arg(1)), ptr(c, c.arg(2)), GLsizei(c.arg(3))); });
	add("glReadBuffer", [this](call &c) { if (host) gl(c).glReadBuffer(GLenum(c.arg(0))); });
	add("glRenderbufferStorage", [this](call &c) { if (host) gl(c).glRenderbufferStorage(GLenum(c.arg(0)), GLenum(c.arg(1)), GLsizei(c.arg(2)), GLsizei(c.arg(3))); });
	add("glTexImage3D", [this](call &c) { if (host) gl(c).glTexImage3D(GLenum(c.arg(0)), GLint(c.arg(1)), GLint(c.arg(2)), GLsizei(c.arg(3)), GLsizei(c.arg(4)), GLsizei(c.arg(5)), GLint(c.arg(6)), GLenum(c.arg(7)), GLenum(c.arg(8)), ptr(c, c.arg(9))); });
	add("glTexParameterf", [this](call &c) { if (host) gl(c).glTexParameterf(GLenum(c.arg(0)), GLenum(c.arg(1)), c.vf(0)); });
	add("glTexStorage2D", [this](call &c) { if (host) gl(c).glTexStorage2D(GLenum(c.arg(0)), GLsizei(c.arg(1)), GLenum(c.arg(2)), GLsizei(c.arg(3)), GLsizei(c.arg(4))); });
	add("glTexSubImage3D", [this](call &c) { if (host) gl(c).glTexSubImage3D(GLenum(c.arg(0)), GLint(c.arg(1)), GLint(c.arg(2)), GLint(c.arg(3)), GLint(c.arg(4)), GLsizei(c.arg(5)), GLsizei(c.arg(6)), GLsizei(c.arg(7)), GLenum(c.arg(8)), GLenum(c.arg(9)), ptr(c, c.arg(10))); });
	add("glUniform1iv", [this](call &c) { if (host) gl(c).glUniform1iv(GLint(c.arg(0)), GLsizei(c.arg(1)), ptr_as<const GLint>(c, c.arg(2), c.x(1) * 4)); });
	add("glUniform1ui", [this](call &c) { if (host) gl(c).glUniform1ui(GLint(c.arg(0)), GLuint(c.arg(1))); });
	add("glUniform1uiv", [this](call &c) { if (host) gl(c).glUniform1uiv(GLint(c.arg(0)), GLsizei(c.arg(1)), ptr_as<const GLuint>(c, c.arg(2), c.x(1) * 4)); });
	add("glUniform2fv", [this](call &c) { if (host) gl(c).glUniform2fv(GLint(c.arg(0)), GLsizei(c.arg(1)), ptr_as<const GLfloat>(c, c.arg(2), c.x(1) * 8)); });
	add("glUniform2iv", [this](call &c) { if (host) gl(c).glUniform2iv(GLint(c.arg(0)), GLsizei(c.arg(1)), ptr_as<const GLint>(c, c.arg(2), c.x(1) * 8)); });
	add("glUniform3fv", [this](call &c) { if (host) gl(c).glUniform3fv(GLint(c.arg(0)), GLsizei(c.arg(1)), ptr_as<const GLfloat>(c, c.arg(2), c.x(1) * 12)); });
	add("glUniformBlockBinding", [this](call &c) { if (host) gl(c).glUniformBlockBinding(GLuint(c.arg(0)), GLuint(c.arg(1)), GLuint(c.arg(2))); });
	add("glUniformMatrix3fv", [this](call &c) { if (host) gl(c).glUniformMatrix3fv(GLint(c.arg(0)), GLsizei(c.arg(1)), GLboolean(c.arg(2)), ptr_as<const GLfloat>(c, c.arg(3), c.x(1) * 36)); });
	add("glVertexAttrib4f", [this](call &c) { if (host) gl(c).glVertexAttrib4f(GLuint(c.arg(0)), c.vf(0), c.vf(1), c.vf(2), c.vf(3)); });
	add("glVertexAttribDivisor", [this](call &c) { if (host) gl(c).glVertexAttribDivisor(GLuint(c.arg(0)), GLuint(c.arg(1))); });
	add("glVertexAttribI4ui", [this](call &c) { if (host) gl(c).glVertexAttribI4ui(GLuint(c.arg(0)), GLuint(c.arg(1)), GLuint(c.arg(2)), GLuint(c.arg(3)), GLuint(c.arg(4))); });
	add("glVertexAttribIPointer", [this](call &c) {
		if (!host) return;
		auto &a = gl(c);
		GLint buffer = 0;
		a.glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &buffer);
		a.glVertexAttribIPointer(GLuint(c.arg(0)), GLint(c.arg(1)), GLenum(c.arg(2)), GLsizei(c.arg(3)), buffer ? reinterpret_cast<const void *>(uintptr_t(c.x(4))) : ptr(c, c.x(4)));
	});

	add("glTransformFeedbackVaryings", [this](call &c) {
		if (!host || c.x(1) > 1024) return;
		host_api &a = gl(c);
		std::vector<std::string> text(size_t(c.x(1)));
		std::vector<const char *> names;
		for (size_t i = 0; i < text.size(); i++) {
			uint64_t addr = 0;
			if (!c.mem().get(c.x(2) + i * 8, addr) || !c.mem().read_string(addr, text[i])) return;
			names.push_back(text[i].c_str());
		}
		a.glTransformFeedbackVaryings(GLuint(c.x(0)), GLsizei(names.size()), names.data(), GLenum(c.x(3)));
		auto &pi = programs[{ host_bound.context, GLuint(c.x(0)) }];
		pi.tf_varyings = std::move(text);
		pi.tf_set = true;
		pi.tf_mode = uint32_t(c.x(3));
	});

	// Fences are opaque guest handles, never host addresses.
	add("glFenceSync", [this](call &c) {
		auto fence = host ? gl(c).glFenceSync(GLenum(c.x(0)), GLbitfield(c.x(1))) : nullptr;
		if (!fence) { c.ret(0); return; }
		guest_fences[next_fence] = fence;
		c.ret(next_fence++);
	});
	add("glDeleteSync", [this](call &c) {
		auto it = guest_fences.find(c.x(0));
		if (it != guest_fences.end()) { gl(c).glDeleteSync(it->second); guest_fences.erase(it); }
	});
	add("glClientWaitSync", [this](call &c) {
		auto it = guest_fences.find(c.x(0));
		c.ret(it == guest_fences.end() ? 0x911d : gl(c).glClientWaitSync(it->second, GLbitfield(c.x(1)), c.x(2)));
	});
	add("glGetSynciv", [this](call &c) {
		auto it = guest_fences.find(c.x(0));
		if (it != guest_fences.end()) gl(c).glGetSynciv(it->second, GLenum(c.x(1)), GLsizei(c.x(2)),
			ptr_as<GLsizei>(c, c.x(3)), ptr_as<GLint>(c, c.x(4)));
	});

	// The mapped range lives in the guest until unmap. The emulator runs guest
	// threads serially, with a separate set of bindings per EGL context.
	add("glMapBufferRange", [this](call &c) {
		const GLenum target = GLenum(c.x(0));
		const uint64_t size = c.x(2);
		if (!host || !api.glMapBufferRange || !api.glUnmapBuffer || !size || size > (1ull << 30)) { c.ret(0); return; }
		auto &a = gl(c);
		auto key = std::make_pair(host_bound.context, target);
		if (mappings.count(key)) { c.ret(0); return; }
		void *data = a.glMapBufferRange(target, GLintptr(c.x(1)), GLsizeiptr(size), GLbitfield(c.x(3)));
		if (!data) { c.ret(0); return; }
		const uint64_t addr = c.mem().map(0, size, spike3_memory::PROT_READ | spike3_memory::PROT_WRITE);
		if (!addr) { a.glUnmapBuffer(target); c.ret(0); return; }
		if (c.x(3) & 1) c.mem().write(addr, data, size);
		// A guest may delete the buffer between calls. Never retain a host pointer.
		a.glUnmapBuffer(target);
		mappings[key] = { addr, size, GLintptr(c.x(1)), (c.x(3) & 2) != 0 };
		c.ret(addr);
	});
	add("glUnmapBuffer", [this](call &c) {
		if (!host) { c.ret(0); return; }
		auto &a = gl(c);
		const GLenum target = GLenum(c.x(0));
		auto it = mappings.find({host_bound.context, target});
		if (it == mappings.end()) { c.ret(0); return; }
		const auto &m = it->second;
		GLboolean ok = 1;
		if (m.write) {
			void *data = a.glMapBufferRange(target, m.offset, GLsizeiptr(m.size), 2 /* GL_MAP_WRITE_BIT */);
			if (data) {
				c.mem().read(m.address, data, m.size);
				ok = a.glUnmapBuffer(target);
			} else ok = 0;
		}
		c.mem().unmap(m.address, m.size);
		mappings.erase(it);
		c.ret(ok);
	});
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
		host_api &a = gl(c);
		a.glShaderSource(GLuint(c.x(0)), GLsizei(count), strings.data(), ptr_as<const GLint>(c, c.x(3), 4 * count));
		std::string combined;
		const uint64_t lengths = c.x(3);
		for (size_t i = 0; i < storage.size(); i++) {
			if (lengths) {
				int32_t len = 0;
				if (c.mem().get(lengths + 4 * i, len) && len >= 0) {
					const size_t n = std::min<size_t>(size_t(len), storage[i].size());
					combined.append(storage[i].data(), n);
					continue;
				}
			}
			combined += storage[i];
		}
		if (auto sit = shaders.find({ host_bound.context, GLuint(c.x(0)) }); sit != shaders.end()) {
			sit->second.source = std::move(combined);
			sit->second.host_compiled = false;
		}
	});
	add_gles_queries(fns);
}
