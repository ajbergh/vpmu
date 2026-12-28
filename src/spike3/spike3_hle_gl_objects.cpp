// license:BSD-3-Clause

// PinMAME Spike 3 subsystem - the game's libGLESv2, as the host stands in for it (objects, textures, queries).
// See spike3_hle_gl.h and spike3_hle_gl_gles.cpp

#include "spike3_gl_impl.h"
#include "../spike2/spike2_s3tc.h"

#include <algorithm>

using namespace spike3_glhost;

namespace {

constexpr GLenum GL_TEXTURE_EXTERNAL_OES = 0x8D65;
constexpr GLenum GL_S3TC_FIRST = 0x83F0, GL_S3TC_LAST = 0x83F3;
// A texture of the board's external images is a plain 2D texture on the host
GLenum target_of(uint64_t t) { return t == GL_TEXTURE_EXTERNAL_OES ? GL_TEXTURE_2D : GLenum(t); }

} // anonymous namespace

void spike3_gl::impl::prune_shaders(uint64_t context)
{
	for (auto it = shaders.begin(); it != shaders.end();) {
		if (it->first.first != context || !it->second.deleted) { ++it; continue; }
		bool attached = false;
		for (const auto &p : programs) {
			if (p.first.first != context) continue;
			if (std::find(p.second.attached.begin(), p.second.attached.end(), it->first.second) != p.second.attached.end()) { attached = true; break; }
		}
		if (attached) ++it;
		else it = shaders.erase(it);
	}
}

void spike3_gl::impl::prune_context(uint64_t context)
{
	for (auto it = shaders.begin(); it != shaders.end();) {
		if (it->first.first == context) it = shaders.erase(it); else ++it;
	}
	for (auto it = programs.begin(); it != programs.end();) {
		if (it->first.first == context) it = programs.erase(it); else ++it;
	}
}

void spike3_gl::impl::add_gles_objects(std::vector<std::pair<std::string, spike3_hle::handler>> &fns)
{
	auto add = [&](const char *name, spike3_hle::handler h) { fns.emplace_back(name, std::move(h)); };
	// glGenX(n, names) and glDeleteX(n, names): the host's names, as they come
	add("glGenBuffers", [this](call &c) { if (host) gl(c).glGenBuffers(GLsizei(c.x(0)), ptr_as<GLuint>(c, c.x(1), 4 * c.x(0))); });
	add("glGenFramebuffers", [this](call &c) { if (host) gl(c).glGenFramebuffers(GLsizei(c.x(0)), ptr_as<GLuint>(c, c.x(1), 4 * c.x(0))); });
	add("glGenTextures", [this](call &c) { if (host) gl(c).glGenTextures(GLsizei(c.x(0)), ptr_as<GLuint>(c, c.x(1), 4 * c.x(0))); });
	add("glGenVertexArrays", [this](call &c) { if (host) gl(c).glGenVertexArrays(GLsizei(c.x(0)), ptr_as<GLuint>(c, c.x(1), 4 * c.x(0))); });
	add("glDeleteBuffers", [this](call &c) { if (host) gl(c).glDeleteBuffers(GLsizei(c.x(0)), ptr_as<const GLuint>(c, c.x(1), 4 * c.x(0))); });
	add("glDeleteFramebuffers", [this](call &c) { if (host) gl(c).glDeleteFramebuffers(GLsizei(c.x(0)), ptr_as<const GLuint>(c, c.x(1), 4 * c.x(0))); });
	add("glDeleteVertexArrays", [this](call &c) { if (host) gl(c).glDeleteVertexArrays(GLsizei(c.x(0)), ptr_as<const GLuint>(c, c.x(1), 4 * c.x(0))); });
	add("glDeleteTextures", [this](call &c) {
		if (!host) return;
		const GLuint *names = ptr_as<const GLuint>(c, c.x(1), 4 * c.x(0));
		for (uint64_t i = 0; names && i < c.x(0); i++) {
			for (auto &b : bos) if (b.second.texture == names[i]) b.second.texture = 0;
			video_textures.erase(names[i]);
		}
		gl(c).glDeleteTextures(GLsizei(c.x(0)), names);
	});
	add("glCreateProgram", [this](call &c) {
		if (!host) { c.ret(1); return; }
		host_api &a = gl(c);
		const GLuint p = a.glCreateProgram();
		if (p) programs[{ host_bound.context, p }] = program_info{};
		c.ret(p);
	});
	add("glCreateShader", [this](call &c) {
		if (!host) { c.ret(1); return; }
		host_api &a = gl(c);
		const uint32_t type = uint32_t(c.x(0));
		const GLuint shader = a.glCreateShader(GLenum(type));
		if (shader) {
			shader_info si;
			si.type = type;
			shaders[{ host_bound.context, shader }] = std::move(si);
		}
		c.ret(shader);
	});
	add("glDeleteProgram", [this](call &c) {
		if (!host) return;
		host_api &a = gl(c);
		const GLuint p = GLuint(c.x(0));
		a.glDeleteProgram(p);
		programs.erase({ host_bound.context, p });
		prune_shaders(host_bound.context);
	});
	add("glDeleteShader", [this](call &c) {
		if (!host) return;
		host_api &a = gl(c);
		const GLuint shader = GLuint(c.x(0));
		a.glDeleteShader(shader);
		if (auto it = shaders.find({ host_bound.context, shader }); it != shaders.end()) it->second.deleted = true;
		prune_shaders(host_bound.context);
	});
	add("glDetachShader", [this](call &c) {
		if (!host) return;
		host_api &a = gl(c);
		const GLuint p = GLuint(c.x(0)), shader = GLuint(c.x(1));
		a.glDetachShader(p, shader);
		if (auto pit = programs.find({ host_bound.context, p }); pit != programs.end()) {
			auto &v = pit->second.attached;
			v.erase(std::remove(v.begin(), v.end(), shader), v.end());
		}
		prune_shaders(host_bound.context);
	});
	add("glBindTexture", [this](call &c) {
		if (!host) return;
		host_api &a = gl(c);
		const GLenum target = target_of(c.x(0));
		const GLuint texture = GLuint(c.x(1));
		a.glBindTexture(target, texture);
		if (target == GL_TEXTURE_2D) bound_2d[host_bound.context] = texture;
	});
	add("glTexParameteri", [this](call &c) { if (host) gl(c).glTexParameteri(target_of(c.x(0)), GLenum(c.x(1)), GLint(c.x(2))); });
	add("glFramebufferTexture2D", [this](call &c) {
		if (host) gl(c).glFramebufferTexture2D(GLenum(c.x(0)), GLenum(c.x(1)), target_of(c.x(2)), GLuint(c.x(3)), GLint(c.x(4)));
	});
	add("glTexImage2D", [this](call &c) {
		// (target, level, internalformat, width, height, border, format, type, pixels)
		if (!host) return;
		host_api &a = gl(c);
		const GLenum target = target_of(c.x(0));
		if (target == GL_TEXTURE_2D) {
			auto b = bound_2d.find(host_bound.context);
			if (b != bound_2d.end()) video_textures.erase(b->second);
		}
		a.glTexImage2D(target, GLint(c.x(1)), GLint(c.x(2)), GLsizei(c.x(3)), GLsizei(c.x(4)), GLint(c.x(5)), GLenum(c.x(6)), GLenum(c.x(7)), ptr(c, c.arg(8)));
	});
	add("glTexSubImage2D", [this](call &c) {
		// (target, level, xoffset, yoffset, width, height, format, type, pixels)
		if (!host) return;
		gl(c).glTexSubImage2D(target_of(c.x(0)), GLint(c.x(1)), GLint(c.x(2)), GLint(c.x(3)), GLsizei(c.x(4)), GLsizei(c.x(5)), GLenum(c.x(6)), GLenum(c.x(7)), ptr(c, c.arg(8)));
	});
	add("glCompressedTexImage2D", [this](call &c) {
		// (target, level, internalformat, width, height, border, imageSize, data)
		if (!host) return;
		GLenum format = GLenum(c.x(2));
		if (format == GL_ETC1_RGB8_OES && !etc1) format = GL_COMPRESSED_RGB8_ETC2;
		const uint64_t size = c.x(6);
		const uint8_t *data = c.x(7) ? static_cast<const uint8_t *>(ptr(c, c.x(7), size)) : nullptr;
		host_api &a = gl(c);
		const GLenum target = target_of(c.x(0));
		if (target == GL_TEXTURE_2D) {
			auto b = bound_2d.find(host_bound.context);
			if (b != bound_2d.end()) video_textures.erase(b->second);
		}
		if (format >= GL_S3TC_FIRST && format <= GL_S3TC_LAST) {
			// Direct3D (under ANGLE) takes S3TC in whole 4x4 blocks only: it goes up decoded
			spike2_s3tc::decode(format, data, size, uint32_t(c.x(3)), uint32_t(c.x(4)), rgba);
			a.glTexImage2D(target, GLint(c.x(1)), GL_RGBA, GLsizei(c.x(3)), GLsizei(c.x(4)), GLint(c.x(5)), GL_RGBA, GL_UNSIGNED_BYTE, rgba.data());
		} else
			a.glCompressedTexImage2D(target, GLint(c.x(1)), format, GLsizei(c.x(3)), GLsizei(c.x(4)), GLint(c.x(5)), GLsizei(size), data);
	});
	add("glCompressedTexSubImage2D", [this](call &c) {
		// (target, level, xoffset, yoffset, width, height, format, imageSize, data)
		if (!host) return;
		GLenum format = GLenum(c.x(6));
		if (format == GL_ETC1_RGB8_OES && !etc1) format = GL_COMPRESSED_RGB8_ETC2;
		const uint64_t size = c.x(7);
		const uint8_t *data = static_cast<const uint8_t *>(ptr(c, c.arg(8), size));
		if (format >= GL_S3TC_FIRST && format <= GL_S3TC_LAST) {
			spike2_s3tc::decode(format, data, size, uint32_t(c.x(4)), uint32_t(c.x(5)), rgba);
			gl(c).glTexSubImage2D(target_of(c.x(0)), GLint(c.x(1)), GLint(c.x(2)), GLint(c.x(3)), GLsizei(c.x(4)), GLsizei(c.x(5)), GL_RGBA, GL_UNSIGNED_BYTE, rgba.data());
		} else
			gl(c).glCompressedTexSubImage2D(target_of(c.x(0)), GLint(c.x(1)), GLint(c.x(2)), GLint(c.x(3)), GLsizei(c.x(4)), GLsizei(c.x(5)), format, GLsizei(size), data);
	});
	add_gles_draw(fns);
}
