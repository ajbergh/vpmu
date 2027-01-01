// license:BSD-3-Clause

// PinMAME Spike 3 subsystem - the game's libGLESv2, as the host stands in for it (state, buffers, shaders,
// strings). See spike3_hle_gl.h. Textures, draws and uniforms are in spike3_hle_gl_draw.cpp.
//
// The game's calls go to ANGLE as they are: the object names are ANGLE's, and a pointer into guest memory is
// a host pointer into the guest's address space, so client-side vertex arrays and indices work as they do
// on the board. Arguments are 64-bit registers here (call::x), floats in the vector registers (call::vf).

#include "spike3_gl_impl.h"
#include "../spike2/spike2_crypto.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <random>

using namespace spike3_glhost;

namespace {

constexpr GLenum GL_PROGRAM_BINARY_LENGTH = 0x8741;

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

// The linked program's identity: the host's GL identity plus every attached shader's type and
// effective source (after samplerExternalOES -> sampler2D), attribute bindings and transform
// feedback varyings. ANGLE's program binary is loaded directly on a hit.
std::string spike3_gl::impl::program_cache_key(uint64_t context, GLuint program) const
{
	if (shader_env.empty()) return {};
	auto pit = programs.find({ context, program });
	if (pit == programs.end() || pit->second.attached.empty()) return {};
	std::string text = shader_env;
	text += "--shaders--\n";
	for (GLuint shader : pit->second.attached) {
		auto sit = shaders.find({ context, shader });
		if (sit == shaders.end() || sit->second.source.empty()) return {};
		text += std::to_string(sit->second.type);
		text += ':';
		text += std::to_string(sit->second.source.size());
		text += ':';
		text.append(sit->second.source);
		text += '\n';
	}
	text += "--attribs--\n";
	for (const auto &a : pit->second.attribs) {
		text += std::to_string(a.second);
		text += ':';
		text += a.first;
		text += '\n';
	}
	text += "--feedback--\n";
	if (pit->second.tf_set) {
		text += std::to_string(pit->second.tf_mode);
		text += '\n';
		for (const std::string &v : pit->second.tf_varyings) {
			text += std::to_string(v.size());
			text += ':';
			text += v;
			text += '\n';
		}
	}
	uint8_t hash[32];
	spike2_crypto::sha256(reinterpret_cast<const uint8_t *>(text.data()), text.size(), hash);
	static const char digits[] = "0123456789abcdef";
	std::string name;
	name.reserve(64);
	for (uint8_t b : hash) {
		name += digits[b >> 4];
		name += digits[b & 15];
	}
	return name;
}

bool spike3_gl::impl::load_program_binary(call &c, uint64_t context, GLuint program, host_api &a)
{
	if (shader_cache_dir.empty() || !a.glProgramBinary || !a.glGetProgramiv) return false;
	const std::string key = program_cache_key(context, program);
	if (key.empty()) return false;
	std::error_code ec;
	const auto path = std::filesystem::u8path(shader_cache_dir) / (key + ".bin");
	if (!std::filesystem::is_regular_file(path, ec)) return false;
	std::ifstream in(path, std::ios::binary);
	if (!in) return false;
	char header[16];
	in.read(header, 16);
	if (!in) return false;
	uint32_t version = 0, format = 0, blob_size = 0;
	std::memcpy(&version, header + 4, 4);
	std::memcpy(&format, header + 8, 4);
	std::memcpy(&blob_size, header + 12, 4);
	if (std::memcmp(header, "S3PB", 4) != 0 || version != 1 || blob_size == 0 || blob_size > (64u << 20)) return false;
	std::vector<uint8_t> blob(blob_size);
	in.read(reinterpret_cast<char *>(blob.data()), std::streamsize(blob_size));
	if (!in || in.gcount() != std::streamsize(blob_size)) return false;
	a.glProgramBinary(program, GLenum(format), blob.data(), GLsizei(blob.size()));
	GLint ok = 0;
	a.glGetProgramiv(program, GL_LINK_STATUS, &ok);
	if (!ok) {
		if (a.glGetError) a.glGetError();
		return false;
	}
	shader_cache_hits++;
	note_once("shader-cache-hit", "gl: persistent shader cache hit");
	(void)c;
	return true;
}

bool spike3_gl::impl::save_program_binary(call &c, uint64_t context, GLuint program, host_api &a)
{
	if (shader_cache_dir.empty() || !a.glGetProgramBinary || !a.glGetProgramiv) return false;
	GLint len = 0;
	a.glGetProgramiv(program, GL_PROGRAM_BINARY_LENGTH, &len);
	if (len <= 0 || len > (64 << 20)) return false;
	std::vector<uint8_t> blob(static_cast<size_t>(len));
	GLsizei written = 0;
	GLenum format = 0;
	a.glGetProgramBinary(program, GLsizei(len), &written, &format, blob.data());
	if (written <= 0 || written > len) return false;
	const std::string key = program_cache_key(context, program);
	if (key.empty()) return false;
	std::error_code ec;
	const auto dir = std::filesystem::u8path(shader_cache_dir);
	std::filesystem::create_directories(dir, ec);
	if (ec) return false;
	char header[16];
	std::memcpy(header, "S3PB", 4);
	const uint32_t version = 1, fmt = uint32_t(format), sz = uint32_t(written);
	std::memcpy(header + 4, &version, 4);
	std::memcpy(header + 8, &fmt, 4);
	std::memcpy(header + 12, &sz, 4);
	const auto path = dir / (key + ".bin");
	if (std::filesystem::exists(path, ec)) return false; // already cached
	static std::atomic<uint64_t> seq{ 0 };
	std::random_device rd;
	const uint64_t token = (uint64_t(rd()) << 32) ^ uint64_t(rd()) ^ (++seq);
	const auto tmp = dir / (key + ".tmp." + std::to_string(token));
	{
		std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
		if (!out) return false;
		out.write(header, 16);
		out.write(reinterpret_cast<const char *>(blob.data()), std::streamsize(written));
		out.flush();
		if (!out) { out.close(); std::filesystem::remove(tmp, ec); return false; }
		out.close();
		if (!out) { std::filesystem::remove(tmp, ec); return false; }
	}
	std::filesystem::rename(tmp, path, ec);
	if (ec) {
		std::error_code ignored;
		std::filesystem::remove(tmp, ignored); // another instance may have won; never delete a good target
		return false;
	}
	note_once("shader-cache-save", "gl: shader program binary cached");
	(void)c;
	return true;
}

void spike3_gl::impl::compile_shader_now(call &c, uint64_t context, GLuint shader, host_api &a)
{
	auto it = shaders.find({ context, shader });
	if (it == shaders.end()) {
		a.glCompileShader(shader);
		return;
	}
	shader_info &si = it->second;
	if (si.host_compiled) return;
	a.glCompileShader(shader);
	GLint ok = 0;
	a.glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
	si.host_compiled = true;
	if (ok) return;
	char text[2048] = {};
	GLsizei n = 0;
	a.glGetShaderInfoLog(shader, sizeof(text) - 1, &n, text);
	note_once("shader" + std::to_string(shader), "gl: shader " + std::to_string(shader) + " does not compile: " + text + "\n--- source:\n" + si.source + "\n---");
	(void)c;
}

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
	add("glAttachShader", [this](call &c) {
		if (!host) return;
		host_api &a = gl(c);
		const GLuint p = GLuint(c.x(0)), shader = GLuint(c.x(1));
		a.glAttachShader(p, shader);
		auto &pi = programs[{ host_bound.context, p }];
		if (std::find(pi.attached.begin(), pi.attached.end(), shader) == pi.attached.end()) pi.attached.push_back(shader);
	});
	add("glBindAttribLocation", [this](call &c) {
		if (!host) return;
		host_api &a = gl(c);
		const std::string name = c.str(2);
		a.glBindAttribLocation(GLuint(c.x(0)), GLuint(c.x(1)), name.c_str());
		programs[{ host_bound.context, GLuint(c.x(0)) }].attribs[name] = int32_t(c.x(1));
	});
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
		const uint64_t ctx = host_bound.context;
		const GLuint shader = GLuint(c.x(0));
		auto it = shaders.find({ ctx, shader });
		if (it != shaders.end()) {
			// The host compile is deferred to glLinkProgram: a cached program binary skips it too.
			it->second.host_compiled = false;
			return;
		}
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
		const uint64_t ctx = host_bound.context;
		if (load_program_binary(c, ctx, p, a)) return;
		if (auto pit = programs.find({ ctx, p }); pit != programs.end())
			for (GLuint shader : pit->second.attached) compile_shader_now(c, ctx, shader, a);
		a.glLinkProgram(p);
		GLint ok = 0;
		a.glGetProgramiv(p, GL_LINK_STATUS, &ok);
		if (ok) {
			save_program_binary(c, ctx, p, a);
			return;
		}
		char text[2048] = {};
		GLsizei n = 0;
		a.glGetProgramInfoLog(p, sizeof(text) - 1, &n, text);
		note_once("program" + std::to_string(p), "gl: program " + std::to_string(p) + " does not link: " + text);
	});
	add_gles_objects(fns);
}
