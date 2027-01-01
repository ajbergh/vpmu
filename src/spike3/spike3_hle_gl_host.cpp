// license:BSD-3-Clause

// PinMAME Spike 3 subsystem - loading the host's EGL and OpenGL ES (ANGLE). See spike3_gl_host.h

#include "spike3_gl_host.h"
#include "spike3_paths.h"

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace spike3_glhost {

namespace {

void *symbol(const host_api &a, const char *name)
{
	void *p = nullptr;
#ifdef _WIN32
	p = reinterpret_cast<void *>(GetProcAddress(static_cast<HMODULE>(a.gles_lib), name));
	if (!p) p = reinterpret_cast<void *>(GetProcAddress(static_cast<HMODULE>(a.egl_lib), name));
#else
	p = dlsym(a.gles_lib, name);
	if (!p) p = dlsym(a.egl_lib, name);
#endif
	return p;
}

} // anonymous namespace

bool open_host(host_api &a, const std::string &dir, std::string &error)
{
#ifdef _WIN32
	auto open = [&](const char *file) {
		const std::string path = dir + "\\" + file;
		return LoadLibraryExW(spike3_paths::widen(path).c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
	};
	a.gles_lib = open("libGLESv2.dll");
	a.egl_lib = open("libEGL.dll");
#elif defined(__APPLE__)
	// macOS has no EGL or GLES of its own: ANGLE's (on Metal), beside the library
	a.gles_lib = dlopen((dir + "/libGLESv2.dylib").c_str(), RTLD_NOW);
	a.egl_lib = dlopen((dir + "/libEGL.dylib").c_str(), RTLD_NOW);
#else
	a.gles_lib = dlopen((dir + "/libGLESv2.so").c_str(), RTLD_NOW);
	a.egl_lib = dlopen((dir + "/libEGL.so").c_str(), RTLD_NOW);
	// none there: the system's (Mesa's, on a Linux desktop)
	if (!a.gles_lib || !a.egl_lib) {
		if (a.gles_lib) dlclose(a.gles_lib);
		if (a.egl_lib) dlclose(a.egl_lib);
		a.gles_lib = dlopen("libGLESv2.so.2", RTLD_NOW);
		a.egl_lib = dlopen("libEGL.so.1", RTLD_NOW);
	}
#endif
	if (!a.gles_lib || !a.egl_lib) { error = "no libEGL/libGLESv2 in " + dir + " or the system's"; return false; }
	std::string missing;
	auto load = [&](auto &fn, const char *name, bool required) {
		void *p = symbol(a, name);
		if (!p && a.eglGetProcAddress) p = a.eglGetProcAddress(name);
		fn = reinterpret_cast<std::remove_reference_t<decltype(fn)>>(p);
		if (!p && required) missing += std::string(missing.empty() ? "" : ", ") + name;
	};
	// eglGetProcAddress first: it finds what the libraries do not export by name
	load(a.eglGetProcAddress, "eglGetProcAddress", true);
#define SPIKE3_LOAD(ret, name, args) load(a.name, #name, true);
#define SPIKE3_LOAD_OPTIONAL(ret, name, args) load(a.name, #name, false);
	SPIKE3_EGL_FUNCTIONS(SPIKE3_LOAD)
	SPIKE3_GL_FUNCTIONS(SPIKE3_LOAD)
	SPIKE3_GL_FUNCTIONS2(SPIKE3_LOAD)
	SPIKE3_GL_OPTIONAL(SPIKE3_LOAD_OPTIONAL)
#undef SPIKE3_LOAD
#undef SPIKE3_LOAD_OPTIONAL
	if (!missing.empty()) { error = "libEGL/libGLESv2 in " + dir + " lack " + missing; return false; }
	return true;
}

} // namespace spike3_glhost
