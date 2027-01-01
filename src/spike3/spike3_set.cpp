// license:BSD-3-Clause

// PinMAME Spike 3 subsystem - a title's stored zip ROM set (see spike3_set.h)

#include "spike3_set.h"

#include <algorithm>
#include <filesystem>
#include <set>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace fs = std::filesystem;

namespace {

#ifdef _WIN32
// A path Windows takes past its 260 characters (a set's deepest clips can exceed it)
std::wstring long_path(const std::string &utf8)
{
	const int n = MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), -1, nullptr, 0);
	std::wstring w(size_t(n > 0 ? n : 1), L'\0');
	MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), -1, w.data(), n);
	w.resize(wcslen(w.c_str()));
	for (auto &c : w) if (c == L'/') c = L'\\';
	if (w.rfind(L"\\\\?\\", 0) == 0) return w;
	wchar_t full[32768];
	const DWORD len = GetFullPathNameW(w.c_str(), 32768, full, nullptr);
	if (!len || len >= 32768) return w;
	std::wstring abs(full, len);
	return abs.rfind(L"\\\\", 0) == 0 ? L"\\\\?\\UNC\\" + abs.substr(2) : L"\\\\?\\" + abs;
}
#endif

uint32_t u16(const uint8_t *z, size_t at) { return uint32_t(z[at] | (z[at + 1] << 8)); }
uint32_t u32(const uint8_t *z, size_t at) { return u16(z, at) | (u16(z, at + 2) << 16); }
uint64_t u64(const uint8_t *z, size_t at) { return uint64_t(u32(z, at)) | (uint64_t(u32(z, at + 4)) << 32); }

bool valid_entry_name(const std::string &name)
{
	if (name.empty() || name.size() > 0xffff || name[0] == '/' || name.find('\\') != std::string::npos) return false;
	if (name.find(':') != std::string::npos) return false;
	size_t at = 0;
	while (at <= name.size()) {
		const size_t slash = name.find('/', at);
		const std::string part = name.substr(at, slash == std::string::npos ? std::string::npos : slash - at);
		if (part.empty() || part == "." || part == "..") return false;
		if (slash == std::string::npos) break;
		at = slash + 1;
	}
	return true;
}

} // anonymous namespace

spike3_set::~spike3_set()
{
	for (const mapping &m : m_maps) {
#ifdef _WIN32
		UnmapViewOfFile(m.view);
#else
		munmap(m.view, m.size);
#endif
	}
}

uint64_t spike3_set::total() const
{
	uint64_t n = 0;
	for (const entry &e : m_entries) n += e.size;
	return n;
}

std::string spike3_set::guest_path(const std::string &name)
{
	std::string n = name;
	while (n.rfind("./", 0) == 0) n = n.substr(2);
	if (n.empty() || n[0] != '/') n.insert(n.begin(), '/');
	return n;
}

const uint8_t *spike3_set::map(const std::string &path, size_t &size, std::string &error)
{
	static const uint8_t empty = 0;
#ifdef _WIN32
	HANDLE f = CreateFileW(long_path(path).c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
	if (f == INVALID_HANDLE_VALUE) { error = "cannot open " + path; return nullptr; }
	LARGE_INTEGER len;
	GetFileSizeEx(f, &len);
	size = size_t(len.QuadPart);
	if (!size) { CloseHandle(f); return &empty; }
	HANDLE m = CreateFileMappingW(f, nullptr, PAGE_READONLY, 0, 0, nullptr);
	CloseHandle(f);
	if (!m) { error = "cannot map " + path; return nullptr; }
	void *v = MapViewOfFile(m, FILE_MAP_READ, 0, 0, 0);
	CloseHandle(m);
	if (!v) { error = "cannot map " + path; return nullptr; }
#else
	const int fd = ::open(path.c_str(), O_RDONLY);
	if (fd < 0) { error = "cannot open " + path; return nullptr; }
	struct stat st;
	if (fstat(fd, &st) != 0) { ::close(fd); error = "cannot open " + path; return nullptr; }
	size = size_t(st.st_size);
	if (!size) { ::close(fd); return &empty; }
	void *v = mmap(nullptr, size, PROT_READ, MAP_PRIVATE, fd, 0);
	::close(fd);
	if (v == MAP_FAILED) { error = "cannot map " + path; return nullptr; }
#endif
	m_maps.push_back({ v, size });
	return static_cast<const uint8_t *>(v);
}

bool spike3_set::open(const std::string &path, std::string &error)
{
	std::error_code ec;
#ifdef _WIN32
	if (fs::is_directory(fs::path(long_path(path)), ec)) { error = path + " is a folder, not a Spike 3 ROM zip"; return false; }
#else
	if (fs::is_directory(fs::path(path), ec)) { error = path + " is a folder, not a Spike 3 ROM zip"; return false; }
#endif
	return open_zip(path, error);
}

// A stored zip, mapped whole: each file's data is where its local header ends
bool spike3_set::open_zip(const std::string &path, std::string &error)
{
	size_t size = 0;
	const uint8_t *z = map(path, size, error);
	if (!z) return false;
	size_t ecd = size >= 22 ? size - 22 : 0;
	while (ecd > 0 && u32(z, ecd) != 0x06054b50 && size - ecd < 22 + 0xffff) ecd--;
	if (size < 22 || u32(z, ecd) != 0x06054b50) { error = path + " is not a zip"; return false; }
	uint64_t count = u16(z, ecd + 10), cd = u32(z, ecd + 16);
	if ((count == 0xffff || cd == 0xffffffff) && ecd >= 20 && u32(z, ecd - 20) == 0x07064b50) { // ZIP64
		const uint64_t e64 = u64(z, ecd - 12);
		if (e64 + 56 > size || u32(z, size_t(e64)) != 0x06064b50) { error = path + ": bad ZIP64 end record"; return false; }
		count = u64(z, size_t(e64) + 32);
		cd = u64(z, size_t(e64) + 48);
	}
	if (cd > size) { error = path + ": bad central directory"; return false; }
	m_entries.clear();
	m_dirs.clear();
	m_by_guest.clear();
	for (uint64_t i = 0, at = cd; i < count; i++) {
		if (at + 46 > size || u32(z, size_t(at)) != 0x02014b50) { error = path + ": bad central directory"; return false; }
		const size_t p = size_t(at);
		const uint32_t method = u16(z, p + 10), name_len = u16(z, p + 28), extra_len = u16(z, p + 30), comment_len = u16(z, p + 32);
		uint64_t length = u32(z, p + 24), local = u32(z, p + 42);
		const bool big_compressed = u32(z, p + 20) == 0xffffffff;
		for (size_t x = p + 46 + name_len; x + 4 <= p + 46 + name_len + extra_len; x += 4 + u16(z, x + 2)) {
			if (u16(z, x) != 0x0001) continue; // the ZIP64 fields, in this order
			size_t v = x + 4;
			if (length == 0xffffffff) { length = u64(z, v); v += 8; }
			if (big_compressed) v += 8;
			if (local == 0xffffffff) local = u64(z, v);
		}
		std::string name(reinterpret_cast<const char *>(z + p + 46), name_len);
		at += 46 + name_len + extra_len + comment_len;
		if (name.empty()) continue;
		while (name.rfind("./", 0) == 0) name = name.substr(2);
		if (name.back() == '/') {
			name.pop_back();
			if (!valid_entry_name(name)) { error = path + ": unsafe entry name " + name; return false; }
			m_dirs.push_back(guest_path(name));
			continue;
		}
		if (!valid_entry_name(name)) { error = path + ": unsafe entry name " + name; return false; }
		if (method != 0) { error = path + ": " + name + " is compressed (a Spike 3 set is stored)"; return false; }
		// The scattered local header is validated when the file is first opened (zip_data)
		if (local > cd || cd - local < 30) { error = path + ": bad local header for " + name; return false; }
		if (length > cd - local - 30) { error = path + ": " + name + " runs past the archive"; return false; }
		const std::string guest = guest_path(name);
		if (m_by_guest.count(guest)) { error = path + ": duplicate entry " + name; return false; }
		m_by_guest[guest] = m_entries.size();
		m_entries.push_back({ name, z + local, size_t(length), &zip_data, z + cd });
	}
	return true;
}

const uint8_t *spike3_set::zip_data(const uint8_t *header, const uint8_t *end, size_t size)
{
	if (!header || !end || header > end || size_t(end - header) < 30) return nullptr;
	if (u32(header, 0) != 0x04034b50) return nullptr;
	const uint64_t data_at = 30ull + u16(header, 26) + u16(header, 28);
	if (data_at > size_t(end - header) || size > size_t(end - header) - data_at) return nullptr;
	return header + data_at;
}

bool spike3_set::is_file(const std::string &guest) const
{
	return m_by_guest.find(guest_path(guest)) != m_by_guest.end();
}

bool spike3_set::view(const std::string &guest, const uint8_t *&data, size_t &size) const
{
	const auto it = m_by_guest.find(guest_path(guest));
	if (it == m_by_guest.end()) return false;
	const entry &e = m_entries[it->second];
	const uint8_t *bytes = e.resolve ? e.resolve(e.data, e.end, e.size) : e.data;
	if (!bytes) return false;
	data = bytes;
	size = e.size;
	return true;
}

bool spike3_set::read(const std::string &guest, std::vector<uint8_t> &out) const
{
	const uint8_t *data = nullptr;
	size_t size = 0;
	if (!view(guest, data, size)) return false;
	out.assign(data, data + size);
	return true;
}

std::vector<std::string> spike3_set::list(const std::string &guest_dir) const
{
	const std::string prefix = guest_dir == "/" ? "/" : guest_dir + "/";
	std::set<std::string> names;
	auto it = m_by_guest.lower_bound(prefix);
	for (; it != m_by_guest.end() && it->first.compare(0, prefix.size(), prefix) == 0; ++it) {
		const std::string &path = it->first;
		if (path.size() == prefix.size()) continue;
		const size_t slash = path.find('/', prefix.size());
		names.insert(path.substr(prefix.size(), slash == std::string::npos ? std::string::npos : slash - prefix.size()));
	}
	return std::vector<std::string>(names.begin(), names.end());
}
