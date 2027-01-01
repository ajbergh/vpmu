// license:BSD-3-Clause

// PinMAME Spike 3 subsystem - a title's ROM set, a self-contained stored zip like Spike 2's
//
// A set is one stored zip (ZIP64 when over 4 GB) whose entries are the extracted filesystem's
// root paths without the leading slash: games/<folder>/game, games/<folder>/image.bin,
// games/<folder>/assets/..., lib/libc.so.6, usr/lib/..., etc. The zip is mapped whole and each
// file's bytes are read where its local header ends as the game opens it; nothing is extracted.

#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

class spike3_set
{
public:
	struct entry
	{
		std::string name;      // its path in the set, '/' separated and root-relative
		const uint8_t *data;   // in the mapping that lives as long as the set: its local header
		size_t size;
		const uint8_t *(*resolve)(const uint8_t *, const uint8_t *, size_t); // local header -> file bytes
		const uint8_t *end;    // the archive's data limit for that header
	};

	spike3_set() = default;
	~spike3_set();
	spike3_set(const spike3_set &) = delete;
	spike3_set &operator=(const spike3_set &) = delete;

	// A stored .zip (ZIP64 when over 4 GB); false with a reason
	bool open(const std::string &path, std::string &error);
	const std::vector<entry> &entries() const { return m_entries; }
	const std::vector<std::string> &directories() const { return m_dirs; }
	uint64_t total() const;

	// The guest path of a set entry ("games/foo/game" -> "/games/foo/game")
	static std::string guest_path(const std::string &name);
	// The bytes of a zip entry whose local header is at `header`; null when the header or its
	// data range lies outside [header, end) or is not a stored-zip local header. Checked lazily
	// on a file's first open/read, so opening a set does not touch its scattered local headers.
	static const uint8_t *zip_data(const uint8_t *header, const uint8_t *end, size_t size);

	bool is_file(const std::string &guest) const;
	// A file's bytes in the mapping, resolved on first use (no copy)
	bool view(const std::string &guest, const uint8_t *&data, size_t &size) const;
	bool read(const std::string &guest, std::vector<uint8_t> &out) const;
	// Direct child names of a guest directory (files and implied directories), sorted
	std::vector<std::string> list(const std::string &guest_dir) const;

private:
	struct mapping { void *view; size_t size; };
	std::vector<mapping> m_maps;
	std::vector<entry> m_entries;
	std::vector<std::string> m_dirs;           // directory entries (empty directories the guest may list)
	std::map<std::string, size_t> m_by_guest; // guest path -> index in m_entries

	const uint8_t *map(const std::string &path, size_t &size, std::string &error);
	bool open_zip(const std::string &path, std::string &error);
};
