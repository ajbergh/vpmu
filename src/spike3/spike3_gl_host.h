// license:BSD-3-Clause

// PinMAME Spike 3 subsystem - the host's EGL and OpenGL ES (ANGLE), as spike3_hle_gl.cpp uses them
//
// The function lists are X-macros, so a name is written once: the member of host_api and the symbol looked
// up in the host's libraries are both made from it.

#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

#if defined(_WIN32) && !defined(_WIN64)
#define SPIKE3_GLAPI __stdcall
#else
#define SPIKE3_GLAPI
#endif

namespace spike3_glhost {

using EGLDisplay = void *;
using EGLConfig = void *;
using EGLSurface = void *;
using EGLContext = void *;
using EGLint = int32_t;
using EGLBoolean = uint32_t;
using GLenum = uint32_t;
using GLuint = uint32_t;
using GLint = int32_t;
using GLsizei = int32_t;
using GLfloat = float;
using GLboolean = uint8_t;
using GLbitfield = uint32_t;
using GLintptr = intptr_t;
using GLsizeiptr = intptr_t;
using GLsync = void *;
using GLuint64 = uint64_t;

constexpr EGLint EGL_NONE = 0x3038, EGL_RED_SIZE = 0x3024, EGL_GREEN_SIZE = 0x3023, EGL_BLUE_SIZE = 0x3022, EGL_ALPHA_SIZE = 0x3021;
constexpr EGLint EGL_DEPTH_SIZE = 0x3025, EGL_STENCIL_SIZE = 0x3026, EGL_SURFACE_TYPE = 0x3033, EGL_PBUFFER_BIT = 0x0001;
constexpr EGLint EGL_RENDERABLE_TYPE = 0x3040, EGL_OPENGL_ES3_BIT = 0x0040;
constexpr EGLint EGL_WIDTH = 0x3057, EGL_HEIGHT = 0x3056;
constexpr EGLint EGL_CONTEXT_MAJOR_VERSION = 0x3098, EGL_CONTEXT_MINOR_VERSION = 0x30FB;
constexpr uint32_t EGL_OPENGL_ES_API = 0x30A0, EGL_SUCCESS = 0x3000, EGL_TRUE = 1;

constexpr GLenum GL_TEXTURE_2D = 0x0DE1, GL_RGBA = 0x1908, GL_RGB = 0x1907, GL_UNSIGNED_BYTE = 0x1401;
constexpr GLenum GL_ARRAY_BUFFER_BINDING = 0x8894, GL_ELEMENT_ARRAY_BUFFER_BINDING = 0x8895, GL_TEXTURE_BINDING_2D = 0x8069;
constexpr GLenum GL_FRAMEBUFFER = 0x8D40, GL_FRAMEBUFFER_BINDING = 0x8CA6;
constexpr GLenum GL_COMPILE_STATUS = 0x8B81, GL_LINK_STATUS = 0x8B82;
constexpr GLenum GL_PIXEL_PACK_BUFFER = 0x88EB, GL_PIXEL_PACK_BUFFER_BINDING = 0x88ED, GL_PIXEL_UNPACK_BUFFER = 0x88EC;
constexpr GLenum GL_PIXEL_UNPACK_BUFFER_BINDING = 0x88EF, GL_INVALID_OPERATION = 0x0502, GL_STREAM_READ = 0x88E1;
constexpr GLenum GL_VENDOR = 0x1F00, GL_RENDERER = 0x1F01, GL_VERSION = 0x1F02, GL_EXTENSIONS = 0x1F03;
constexpr GLenum GL_SHADING_LANGUAGE_VERSION = 0x8B8C, GL_NUM_EXTENSIONS = 0x821D;
constexpr GLenum GL_ETC1_RGB8_OES = 0x8D64, GL_COMPRESSED_RGB8_ETC2 = 0x9274, GL_BGRA_EXT = 0x80E1;
constexpr GLbitfield GL_MAP_READ_BIT = 0x0001;

// What the game's calls come to: the host's own functions of the same names
#define SPIKE3_GL_FUNCTIONS(X) \
	X(void, glActiveTexture, (GLenum)) \
	X(void, glAttachShader, (GLuint, GLuint)) \
	X(void, glBindAttribLocation, (GLuint, GLuint, const char *)) \
	X(void, glBindBuffer, (GLenum, GLuint)) \
	X(void, glBeginTransformFeedback, (GLenum)) \
	X(void, glBindBufferBase, (GLenum, GLuint, GLuint)) \
	X(void, glBindBufferRange, (GLenum, GLuint, GLuint, GLintptr, GLsizeiptr)) \
	X(void, glBindRenderbuffer, (GLenum, GLuint)) \
	X(void, glBlendColor, (GLfloat, GLfloat, GLfloat, GLfloat)) \
	X(void, glClearBufferfv, (GLenum, GLint, const GLfloat *)) \
	X(void, glClearDepthf, (GLfloat)) \
	X(void, glColorMask, (GLboolean, GLboolean, GLboolean, GLboolean)) \
	X(void, glCompressedTexImage3D, (GLenum, GLint, GLenum, GLsizei, GLsizei, GLsizei, GLint, GLsizei, const void *)) \
	X(void, glCompressedTexSubImage3D, (GLenum, GLint, GLint, GLint, GLint, GLsizei, GLsizei, GLsizei, GLenum, GLsizei, const void *)) \
	X(void, glCopyBufferSubData, (GLenum, GLenum, GLintptr, GLintptr, GLsizeiptr)) \
	X(void, glCullFace, (GLenum)) \
	X(void, glDeleteQueries, (GLsizei, const GLuint *)) \
	X(void, glDeleteRenderbuffers, (GLsizei, const GLuint *)) \
	X(void, glDepthFunc, (GLenum)) \
	X(void, glDepthMask, (GLboolean)) \
	X(void, glDrawArraysInstanced, (GLenum, GLint, GLsizei, GLsizei)) \
	X(void, glDrawBuffers, (GLsizei, const GLenum *)) \
	X(void, glDrawElementsInstanced, (GLenum, GLsizei, GLenum, const void *, GLsizei)) \
	X(void, glEndTransformFeedback, ()) \
	X(void, glFramebufferRenderbuffer, (GLenum, GLenum, GLenum, GLuint)) \
	X(void, glFramebufferTextureLayer, (GLenum, GLenum, GLuint, GLint, GLint)) \
	X(void, glFrontFace, (GLenum)) \
	X(void, glGenQueries, (GLsizei, GLuint *)) \
	X(void, glGenRenderbuffers, (GLsizei, GLuint *)) \
	X(void, glGenerateMipmap, (GLenum)) \
	X(void, glGetFloatv, (GLenum, GLfloat *)) \
	X(void, glGetInteger64v, (GLenum, int64_t *)) \
	X(void, glGetProgramBinary, (GLuint, GLsizei, GLsizei *, GLenum *, void *)) \
	X(void, glGetSynciv, (GLsync, GLenum, GLsizei, GLsizei *, GLint *)) \
	X(GLuint, glGetUniformBlockIndex, (GLuint, const char *)) \
	X(void, glPixelStorei, (GLenum, GLint)) \
	X(void, glProgramBinary, (GLuint, GLenum, const void *, GLsizei)) \
	X(void, glReadBuffer, (GLenum)) \
	X(void, glRenderbufferStorage, (GLenum, GLenum, GLsizei, GLsizei)) \
	X(void, glTexImage3D, (GLenum, GLint, GLint, GLsizei, GLsizei, GLsizei, GLint, GLenum, GLenum, const void *)) \
	X(void, glTexParameterf, (GLenum, GLenum, GLfloat)) \
	X(void, glTexStorage2D, (GLenum, GLsizei, GLenum, GLsizei, GLsizei)) \
	X(void, glTexSubImage3D, (GLenum, GLint, GLint, GLint, GLint, GLsizei, GLsizei, GLsizei, GLenum, GLenum, const void *)) \
	X(void, glTransformFeedbackVaryings, (GLuint, GLsizei, const char *const *, GLenum)) \
	X(void, glUniform1iv, (GLint, GLsizei, const GLint *)) \
	X(void, glUniform1ui, (GLint, GLuint)) \
	X(void, glUniform1uiv, (GLint, GLsizei, const GLuint *)) \
	X(void, glUniform2fv, (GLint, GLsizei, const GLfloat *)) \
	X(void, glUniform2iv, (GLint, GLsizei, const GLint *)) \
	X(void, glUniform3fv, (GLint, GLsizei, const GLfloat *)) \
	X(void, glUniformBlockBinding, (GLuint, GLuint, GLuint)) \
	X(void, glUniformMatrix3fv, (GLint, GLsizei, GLboolean, const GLfloat *)) \
	X(void, glVertexAttrib4f, (GLuint, GLfloat, GLfloat, GLfloat, GLfloat)) \
	X(void, glVertexAttribDivisor, (GLuint, GLuint)) \
	X(void, glVertexAttribI4ui, (GLuint, GLuint, GLuint, GLuint, GLuint)) \
	X(void, glVertexAttribIPointer, (GLuint, GLint, GLenum, GLsizei, const void *)) \
	X(void, glBlitFramebuffer, (GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLenum, GLenum)) \
	X(void, glBindFramebuffer, (GLenum, GLuint)) \
	X(void, glBindTexture, (GLenum, GLuint)) \
	X(void, glBindVertexArray, (GLuint)) \
	X(void, glBlendEquation, (GLenum)) \
	X(void, glBlendEquationSeparate, (GLenum, GLenum)) \
	X(void, glBlendFunc, (GLenum, GLenum)) \
	X(void, glBlendFuncSeparate, (GLenum, GLenum, GLenum, GLenum)) \
	X(void, glBufferData, (GLenum, GLsizeiptr, const void *, GLenum)) \
	X(void, glBufferSubData, (GLenum, GLintptr, GLsizeiptr, const void *)) \
	X(GLenum, glCheckFramebufferStatus, (GLenum)) \
	X(void, glClear, (GLbitfield)) \
	X(void, glClearColor, (GLfloat, GLfloat, GLfloat, GLfloat)) \
	X(GLenum, glClientWaitSync, (GLsync, GLbitfield, GLuint64)) \
	X(void, glCompileShader, (GLuint)) \
	X(void, glCompressedTexImage2D, (GLenum, GLint, GLenum, GLsizei, GLsizei, GLint, GLsizei, const void *)) \
	X(void, glCompressedTexSubImage2D, (GLenum, GLint, GLint, GLint, GLsizei, GLsizei, GLenum, GLsizei, const void *)) \
	X(GLuint, glCreateProgram, ()) \
	X(GLuint, glCreateShader, (GLenum)) \
	X(void, glDeleteBuffers, (GLsizei, const GLuint *)) \
	X(void, glDeleteFramebuffers, (GLsizei, const GLuint *)) \
	X(void, glDeleteProgram, (GLuint)) \
	X(void, glDeleteShader, (GLuint)) \
	X(void, glDeleteSync, (GLsync)) \
	X(void, glDeleteTextures, (GLsizei, const GLuint *)) \
	X(void, glDeleteVertexArrays, (GLsizei, const GLuint *)) \
	X(void, glDetachShader, (GLuint, GLuint)) \
	X(void, glDisable, (GLenum)) \
	X(void, glDisableVertexAttribArray, (GLuint)) \
	X(void, glDrawArrays, (GLenum, GLint, GLsizei)) \
	X(void, glDrawElements, (GLenum, GLsizei, GLenum, const void *)) \
	X(void, glDrawRangeElements, (GLenum, GLuint, GLuint, GLsizei, GLenum, const void *)) \
	X(void, glEnable, (GLenum)) \
	X(void, glEnableVertexAttribArray, (GLuint)) \
	X(GLsync, glFenceSync, (GLenum, GLbitfield)) \
	X(void, glFinish, ()) \
	X(void, glFlush, ()) \
	X(void, glFramebufferTexture2D, (GLenum, GLenum, GLenum, GLuint, GLint)) \
	X(void, glGenBuffers, (GLsizei, GLuint *)) \
	X(void, glGenFramebuffers, (GLsizei, GLuint *)) \
	X(void, glGenTextures, (GLsizei, GLuint *)) \
	X(void, glGenVertexArrays, (GLsizei, GLuint *))

#define SPIKE3_GL_FUNCTIONS2(X) \
	X(GLint, glGetAttribLocation, (GLuint, const char *)) \
	X(void, glGetBooleanv, (GLenum, GLboolean *)) \
	X(GLenum, glGetError, ()) \
	X(void, glGetIntegerv, (GLenum, GLint *)) \
	X(void, glGetProgramInfoLog, (GLuint, GLsizei, GLsizei *, char *)) \
	X(void, glGetProgramiv, (GLuint, GLenum, GLint *)) \
	X(void, glGetShaderInfoLog, (GLuint, GLsizei, GLsizei *, char *)) \
	X(void, glGetShaderSource, (GLuint, GLsizei, GLsizei *, char *)) \
	X(void, glGetShaderiv, (GLuint, GLenum, GLint *)) \
	X(const uint8_t *, glGetString, (GLenum)) \
	X(GLint, glGetUniformLocation, (GLuint, const char *)) \
	X(GLboolean, glIsEnabled, (GLenum)) \
	X(void, glLineWidth, (GLfloat)) \
	X(void, glLinkProgram, (GLuint)) \
	X(void, glReadPixels, (GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, void *)) \
	X(void, glScissor, (GLint, GLint, GLsizei, GLsizei)) \
	X(void, glShaderSource, (GLuint, GLsizei, const char *const *, const GLint *)) \
	X(void, glTexImage2D, (GLenum, GLint, GLint, GLsizei, GLsizei, GLint, GLenum, GLenum, const void *)) \
	X(void, glTexParameteri, (GLenum, GLenum, GLint)) \
	X(void, glTexSubImage2D, (GLenum, GLint, GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, const void *)) \
	X(void, glUniform1f, (GLint, GLfloat)) \
	X(void, glUniform1i, (GLint, GLint)) \
	X(void, glUniform2f, (GLint, GLfloat, GLfloat)) \
	X(void, glUniform3f, (GLint, GLfloat, GLfloat, GLfloat)) \
	X(void, glUniform4f, (GLint, GLfloat, GLfloat, GLfloat, GLfloat)) \
	X(void, glUniform4fv, (GLint, GLsizei, const GLfloat *)) \
	X(void, glUniformMatrix4fv, (GLint, GLsizei, GLboolean, const GLfloat *)) \
	X(void, glUseProgram, (GLuint)) \
	X(void, glVertexAttribPointer, (GLuint, GLint, GLenum, GLboolean, GLsizei, const void *)) \
	X(void, glViewport, (GLint, GLint, GLsizei, GLsizei))

// The ES 3 calls the frame's readback uses: optional (the readback is synchronous without them)
#define SPIKE3_GL_OPTIONAL(X) \
	X(void *, glMapBufferRange, (GLenum, GLintptr, GLsizeiptr, GLbitfield)) \
	X(GLboolean, glUnmapBuffer, (GLenum))

#define SPIKE3_EGL_FUNCTIONS(X) \
	X(EGLDisplay, eglGetDisplay, (void *)) \
	X(EGLBoolean, eglInitialize, (EGLDisplay, EGLint *, EGLint *)) \
	X(EGLBoolean, eglBindAPI, (uint32_t)) \
	X(EGLBoolean, eglChooseConfig, (EGLDisplay, const EGLint *, EGLConfig *, EGLint, EGLint *)) \
	X(EGLSurface, eglCreatePbufferSurface, (EGLDisplay, EGLConfig, const EGLint *)) \
	X(EGLContext, eglCreateContext, (EGLDisplay, EGLConfig, EGLContext, const EGLint *)) \
	X(EGLBoolean, eglDestroyContext, (EGLDisplay, EGLContext)) \
	X(EGLBoolean, eglMakeCurrent, (EGLDisplay, EGLSurface, EGLSurface, EGLContext)) \
	X(EGLSurface, eglCreateWindowSurface, (EGLDisplay, EGLConfig, void *, const EGLint *)) \
	X(EGLBoolean, eglDestroySurface, (EGLDisplay, EGLSurface)) \
	X(EGLBoolean, eglTerminate, (EGLDisplay)) \
	X(EGLBoolean, eglSwapInterval, (EGLDisplay, EGLint)) \
	X(EGLBoolean, eglSwapBuffers, (EGLDisplay, EGLSurface)) \
	X(EGLint, eglGetError, ()) \
	X(void *, eglGetProcAddress, (const char *))

// The host's entry points. One the host's libraries lack stays null: the required ones fail open_host()
struct host_api
{
	void *egl_lib = nullptr, *gles_lib = nullptr; // HMODULE on Windows
#define SPIKE3_MEMBER(ret, name, args) ret (SPIKE3_GLAPI *name) args = nullptr;
	SPIKE3_GL_FUNCTIONS(SPIKE3_MEMBER)
	SPIKE3_GL_FUNCTIONS2(SPIKE3_MEMBER)
	SPIKE3_GL_OPTIONAL(SPIKE3_MEMBER)
	SPIKE3_EGL_FUNCTIONS(SPIKE3_MEMBER)
#undef SPIKE3_MEMBER
};

// Loads ANGLE's (or the system's) libEGL and libGLESv2 from `dir`; false with the reason when they are not
// there or lack what is needed
bool open_host(host_api &a, const std::string &dir, std::string &error);

} // namespace spike3_glhost
