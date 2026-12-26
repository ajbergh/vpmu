// license:BSD-3-Clause

// PinMAME owns the playback clock. The guest starts with eight seconds of
// kernel uptime, so the inventory deadline is relative to os.start().
#include "spike3_public.h"
#include "spike3_root.h"
#include "spike3_set.h"
#include "spike3_patches.h"
#include "spike3_cpu.h"
#include "spike3_memory.h"
#include "../spike2/spike2_crypto.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <memory>
#ifdef _WIN32
#define NOMINMAX
#include <windows.h>
#endif

namespace {
struct profile {
	const char *set, *stem, *folder, *version, *digest;
	bool large;
};
#define S3_SET(id, title, stem, folder, version, digest, large) { #id, stem, folder, version, digest, large },
constexpr profile profiles[] = {
#include "spike3_sets.inc"
};
#undef S3_SET

std::string angle()
{
	for (const char *key : { "SPIKE3_ANGLE", "SPIKE2_ANGLE" })
		if (auto dir = std::getenv(key); dir && *dir) return dir;
#ifdef _WIN32
	HMODULE module = nullptr;
	char path[MAX_PATH];
	if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
		reinterpret_cast<LPCSTR>(&angle), &module) && GetModuleFileNameA(module, path, MAX_PATH))
		return std::filesystem::path(path).parent_path().string();
#endif
	return ".";
}

struct session {
	spike3_set set; // first: its zip mapping outlives the machine that reads it
	spike3_memory mem;
	spike3_cpu cpu{mem};
	spike3_linux os{cpu, mem};
	spike3_machine board{mem};
	std::vector<uint8_t> pixels, pixels2, saved;
	unsigned sequence = 0, sequence2 = 0;
	uint64_t inventory_due = 0;
	void (*log)(const char *);
	bool stopped = false;
};
std::unique_ptr<session> active;
std::string table_images;

bool matches(const std::string &path, const profile &p, const spike3_set *set = nullptr)
{
	std::vector<uint8_t> file;
	if (set) { if (!set->read(path, file)) return false; }
	else file = spike3_root::read_host_file(path);
	if (file.empty()) return false;

	uint8_t hash[32];
	spike2_crypto::sha256(file.data(), file.size(), hash);
	const char digits[] = "0123456789abcdef";
	std::string digest;
	for (uint8_t byte : hash) {
		digest += digits[byte >> 4];
		digest += digits[byte & 15];
	}
	if (*p.digest) return digest == p.digest;
	for (auto &other : profiles) if (digest == other.digest) return false;
	return true;
}
const profile *resolve(const char *set, const char *root, std::string &base)
{
	const profile *p = nullptr;
	for (auto &entry : profiles) if (!std::strcmp(entry.set, set)) p = &entry;
	if (!p) return nullptr;
	base = root;
	if (base.empty()) {
		const char *images = table_images.empty() ? std::getenv("SPIKE3_IMAGES") : table_images.c_str();
		if (!images || !*images) return nullptr;
		const std::string stem = std::string(images) + "/" + p->stem + "-" + p->version;
		const std::string folder = std::string(images) + "/" + p->folder + "-" + p->version;
		base = stem;
		if (!std::filesystem::exists(base)) base = folder;
		if (!std::filesystem::exists(base)) base = stem + ".zip";
		if (!std::filesystem::exists(base)) base = folder + ".zip";
	}
	return p;
}
}

void s3_images(const char *directory)
{
	table_images = directory ? directory : "";
}

int s3_present(const char *set, const char *root)
try {
	std::string base;
	const auto *p = resolve(set, root, base);
	if (!p) return 0;
	std::error_code ec;
	if (std::filesystem::is_directory(base, ec))
		return std::filesystem::is_regular_file(base + "/games/" + p->folder + "/game", ec) ? 1 : 0;
	spike3_set zip;
	std::string error;
	return zip.open(base, error) && zip.is_file(std::string("/games/") + p->folder + "/game") ? 1 : 0;
} catch (const std::exception &) { return 0; }

int s3_start(const char *set, const char *root, const uint8_t *nv, unsigned size, void (*log_line)(const char *))
try {
	if (active) return 0;
	std::string base;
	const auto *p = resolve(set, root, base);
	if (!p) { log_line("Missing SPIKE 3 ROM set (folder or zip) or SPIKE3_IMAGES"); return 0; }
	auto owned = std::make_unique<session>();
	session &s = *owned;
	s.log = log_line;
	const std::string game = std::string("/games/") + p->folder + "/game";
	std::error_code ec;
	const bool folder = std::filesystem::is_directory(base, ec);
	if (folder) {
		if (!matches(base + game, *p)) { log_line("Missing game or executable hash mismatch"); return 0; }
	} else {
		std::string error;
		if (!s.set.open(base, error)) { log_line(error.c_str()); return 0; }
		if (!matches(game, *p, &s.set)) { log_line("Missing game or executable hash mismatch"); return 0; }
	}
	if (!*p->digest) log_line("No executable hash available for this release. Version unverified.");
	if (!s.mem.ok()) { log_line("Guest address space unavailable"); return 0; }
	spike3_machine::config board;
	spike3_linux::config cfg;
	spike3_root::configure(board, cfg, base, p->folder, game, "000000", p->version, folder ? nullptr : &s.set);
	board.boards = spike3_titles::boards_for(p->folder, p->large, p->version);
	cfg.log = board.log = [log_line](const std::string &msg) { log_line(msg.c_str()); };
	s.pixels.resize(S3_WIDTH * S3_HEIGHT * 4);
	board.display.lcd_width = S3_WIDTH;
	board.display.lcd_height = S3_HEIGHT;
	board.display.lcd_storage = s.pixels;
	board.display.bgra = true;
	board.display.gl_dir = angle();
	board.display.want_frame = [](uint64_t, uint64_t) { return true; };
	board.display.on_frame = [&s](const uint8_t *, uint32_t w, uint32_t h, uint64_t, uint64_t) {
		if (w == S3_WIDTH && h == S3_HEIGHT) ++s.sequence;
	};
	if (board.secondary_width && board.secondary_height) {
		s.pixels2.resize(size_t(S3_WIDTH2) * S3_HEIGHT2 * 4);
		board.display.secondary_lcd_width = S3_WIDTH2;
		board.display.secondary_lcd_height = S3_HEIGHT2;
		board.display.secondary_lcd_storage = s.pixels2;
		board.display.on_secondary_frame = [&s](const uint8_t *, uint32_t w, uint32_t h, uint64_t, uint64_t) {
			if (w == S3_WIDTH2 && h == S3_HEIGHT2) ++s.sequence2;
		};
	}
	s.board.start(board);
	s.board.outputs().set_game_held(board.game_held);
	s.board.outputs().pokemon_servos = !std::strcmp(p->folder, "pokemon_le");
	if (!s.board.graphics().drawing()) { log_line("ANGLE unavailable. Set SPIKE3_ANGLE."); return 0; }
	s.board.configure(cfg);
	// The saved block: "S1ST" (as Spike 2's), a version, then two [length, u32][bytes] parts: the files
	// the game wrote (spike3_vfs::save()) and its EEPROMs (spike3_machine::eeprom_nvram()). Sets made
	// before this stored the written files alone ("S1NV") and still load that way
	std::vector<uint8_t> eeproms;
	const char *how = "nvram: a new machine";
	if (size) {
		bool whole = false;
		if (size >= 5 && !std::memcmp(nv, "S1ST", 4) && nv[4] == 1) {
			std::pair<const uint8_t *, size_t> parts[2] = { { nullptr, 0 }, { nullptr, 0 } };
			size_t p = 5;
			whole = true;
			for (int i = 0; i < 2; i++) {
				if (size - p < 4) { whole = false; break; }
				const size_t n = size_t(nv[p]) | (size_t(nv[p + 1]) << 8) | (size_t(nv[p + 2]) << 16) | (size_t(nv[p + 3]) << 24);
				p += 4;
				if (size - p < n) { whole = false; break; }
				parts[i] = { nv + p, n };
				p += n;
			}
			if (whole && p == size) {
				cfg.nvram.assign(parts[0].first, parts[0].first + parts[0].second);
				eeproms.assign(parts[1].first, parts[1].first + parts[1].second);
				how = "nvram: restored the written files and the EEPROMs";
			}
		} else {
			cfg.nvram.assign(nv, nv + size);
			whole = true;
			how = "nvram: restored the written files (an older block; the EEPROMs start blank)";
		}
		if (!whole) { log_line("Invalid Spike 3 NVRAM"); return 0; }
	}
	if (!eeproms.empty()) s.board.set_eeprom_nvram(eeproms.data(), eeproms.size());
	std::string error;
	if (!s.os.start(cfg, error)) { log_line(error.c_str()); return 0; }
	// Kiki's Spike 3 runtime applies the profile's verified patch table by default (spike3_patches.h):
	// factory config query call sites return valid, and the video decoder's get_format branch is a NOP.
	{
		const spike3_patch_report r = spike3_apply_profile_patches(s.mem, p->folder, p->version);
		if (r.supported) {
			char text[512];
			std::snprintf(text, sizeof(text), "patches: %s %s: %d applied, %d already, %d refused%s%s",
				p->folder, p->version, r.applied, r.already, r.refused, r.refused ? ": " : "", r.detail.c_str());
			log_line(text);
		}
	}
	log_line(how);
	s.inventory_due = s.os.now_ns() + 500000000;
	active = std::move(owned);
	return 1;
} catch (const std::exception &e) {
	log_line(e.what());
	return 0;
}

void s3_run(int us)
{
	if (!active || active->stopped || us <= 0) return;
	session &s = *active;
	try {
		if (s.os.run(int64_t(us) * 1500) != spike3_linux::status::running) {
			s.stopped = true;
			s.log(s.os.stop_reason().c_str());
		}
		if (!s.board.inventory().found && s.os.now_ns() >= s.inventory_due) {
			s.board.load_inventory(s.os.program_end());
			s.inventory_due = s.os.now_ns() + 1000000000;
			if (s.board.inventory().found) {
				s.board.apply_profile_rest_states();
				s.log("Device inventory ready");
			}
		}
	} catch (const std::exception &e) {
		s.stopped = true;
		s.log(e.what());
	}
}

int s3_power_down(int max_ms)
{
	if (!active || active->stopped || max_ms <= 0) return 0;
	// the guest runs at 1.5 GHz: slices of 1 ms of its time
	return active->os.power_down(uint64_t(max_ms) * 1000000ull, 1500 * 1000) ? 1 : 0;
}

void s3_stop() { active.reset(); }

unsigned s3_save(uint8_t *dst, unsigned capacity)
{
	if (!active || active->stopped) return 0;
	auto &s = *active;
	if (!dst) {
		std::vector<uint8_t> block = { 'S', '1', 'S', 'T', 1 };
		for (const std::vector<uint8_t> &part : { s.os.vfs().save(), s.board.eeprom_nvram() }) {
			for (int i = 0; i < 4; i++) block.push_back(uint8_t(uint32_t(part.size()) >> (8 * i)));
			block.insert(block.end(), part.begin(), part.end());
		}
		s.saved = std::move(block);
	}
	else if (capacity >= s.saved.size()) std::memcpy(dst, s.saved.data(), s.saved.size());
	else return 0;
	return unsigned(s.saved.size());
}

void s3_io(int (*read_switch)(int), uint8_t *sol, unsigned nsol, uint8_t *lamp, unsigned nlamp)
{
	std::memset(sol, 0, nsol);
	if (lamp) std::memset(lamp, 0, nlamp);
	if (!active || active->stopped) return;
	auto &s = *active;
	const uint64_t now = s.os.now_ns();
	for (auto &sw : s.board.inventory().switches)
		s.board.set_switch(uint8_t(sw.node), uint8_t(sw.bit), read_switch(sw.manual_id) != 0, now);
	s.board.outputs().sample(now, sol, nsol, lamp, nlamp);
}

const uint8_t *s3_lcd(unsigned *sequence)
{
	*sequence = active ? active->sequence : 0;
	return *sequence ? active->pixels.data() : nullptr;
}

const uint8_t *s3_lcd1(unsigned *sequence)
{
	*sequence = active && !active->pixels2.empty() ? active->sequence2 : 0;
	return *sequence ? active->pixels2.data() : nullptr;
}

void s3_audio(int16_t **channels, int frames)
{
	for (int c = 0; c < 2; ++c) std::fill_n(channels[c], frames, 0);
	if (!active || active->stopped) return;
	active->board.audio().mix(channels, frames);
}
