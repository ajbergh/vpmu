// license:BSD-3-Clause

// PinMAME Spike 3 subsystem - files and folders on the host by UTF-8 paths, whatever letters are in their names

#pragma once

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace spike3_paths {

#if defined(_WIN32)
// UTF-8 to UTF-16 (Windows' native path and wide-string encoding)
inline std::wstring widen(const std::string &utf8)
{
	if (utf8.empty()) return {};
	const int n = MultiByteToWideChar(CP_UTF8, 0, utf8.data(), int(utf8.size()), nullptr, 0);
	if (n <= 0) return {};
	std::wstring wide(size_t(n), L'\0');
	MultiByteToWideChar(CP_UTF8, 0, utf8.data(), int(utf8.size()), wide.data(), n);
	return wide;
}

// UTF-16 to UTF-8
inline std::string narrow(const std::wstring &wide)
{
	if (wide.empty()) return {};
	const int n = WideCharToMultiByte(CP_UTF8, 0, wide.data(), int(wide.size()), nullptr, 0, nullptr, nullptr);
	if (n <= 0) return {};
	std::string utf8(size_t(n), '\0');
	WideCharToMultiByte(CP_UTF8, 0, wide.data(), int(wide.size()), utf8.data(), n, nullptr, nullptr);
	return utf8;
}
#endif

// A UTF-8 path as a std::filesystem::path (on Windows u8path converts to UTF-16; path(string) would
// read it in the process's ANSI code page)
inline std::filesystem::path from_utf8(const std::string &utf8)
{
#if defined(_WIN32)
	return std::filesystem::u8path(utf8);
#else
	return std::filesystem::path(utf8);
#endif
}

// A std::filesystem::path as UTF-8, whatever the host's native encoding
inline std::string to_utf8(const std::filesystem::path &p)
{
	const auto s = p.u8string();
	return std::string(s.begin(), s.end());
}

// fopen() with a UTF-8 path, on every host
inline std::FILE *open(const std::string &path, const char *mode)
{
#if defined(_WIN32)
	const std::filesystem::path p = from_utf8(path);
	const std::wstring m = widen(mode ? mode : "");
	return _wfopen(p.c_str(), m.c_str());
#else
	return std::fopen(path.c_str(), mode);
#endif
}

// A path an environment variable names, as UTF-8 (on Windows getenv() has it in the process's code
// page); "" without one
inline std::string from_environment(const char *name)
{
#if defined(_WIN32)
	const std::wstring wname = widen(name ? name : "");
	if (wname.empty()) return {};
	DWORD n = GetEnvironmentVariableW(wname.c_str(), nullptr, 0);
	if (!n) return {};
	std::wstring value(size_t(n), L'\0');
	n = GetEnvironmentVariableW(wname.c_str(), value.data(), n);
	if (!n || n >= value.size()) return {};
	value.resize(size_t(n));
	return narrow(value);
#else
	const char *value = std::getenv(name);
	return value ? value : "";
#endif
}

// True when an environment variable exists, even with an empty value
inline bool environment_present(const char *name)
{
#if defined(_WIN32)
	const std::wstring wname = widen(name ? name : "");
	if (wname.empty()) return false;
	SetLastError(ERROR_SUCCESS);
	const DWORD n = GetEnvironmentVariableW(wname.c_str(), nullptr, 0);
	return n > 0 || GetLastError() != ERROR_ENVVAR_NOT_FOUND;
#else
	return name && std::getenv(name) != nullptr;
#endif
}

} // namespace spike3_paths
