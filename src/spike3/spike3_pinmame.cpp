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
#include <chrono>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <mutex>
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

struct input_edge
{
	int sw = 0;
	bool closed = false;
	uint64_t wall_us = 0;
};
struct input_switch
{
	bool presented = false;
	uint64_t hold_until_ns = 0;
	std::deque<input_edge> pending;
};
struct session {
	std::unique_ptr<spike3_set> set; // first: its zip mapping outlives the machine that reads it
	spike3_memory mem;
	spike3_cpu cpu{mem};
	spike3_linux os{cpu, mem};
	spike3_machine board{mem};
	std::vector<uint8_t> game_bytes; // folder-mode executable read once for its hash and the ELF load
	std::vector<uint8_t> pixels, saved;
	std::unique_ptr<uint8_t[]> lcd2_surface; // fixed for the session; never reallocated while callbacks read it
	size_t lcd2_size = 0;
	const uint8_t *lcd_surface = nullptr;
	bool lcd_direct = false, lcd2_direct = false;
	unsigned lcd2_stride = 0;
	unsigned sequence = 0, sequence2 = 0;
	uint64_t inventory_due = 0;
	void (*log)(const char *);
	bool stopped = false;
	std::mutex input_lock;
	std::deque<input_edge> input_edges;   // host/emulation edges, any thread -> s3_io
	std::map<int, input_switch> input_switches; // per PinMAME switch number: replay state
	size_t input_inventory_size = 0;
	// Opt-in host stress-test trace (SPIKE3_INPUT_TRACE=<file>, optional SPIKE3_INPUT_TRACE_SWITCHES=7,8,9,10)
	std::ofstream input_trace;
	std::mutex trace_lock;
	bool input_trace_enabled = false;
	std::vector<int> input_trace_switches;
	uint64_t input_trace_tick = 0;
	void trace(const std::string &line)
	{
		if (!input_trace_enabled) return;
		std::lock_guard<std::mutex> lock(trace_lock);
		input_trace << line << '\n';
	}
};
std::unique_ptr<session> active;
std::vector<uint8_t> pending_blocks; // the translated-block list for the next s3_start
std::string table_images;

uint64_t host_wall_us()
{
	using namespace std::chrono;
	return uint64_t(duration_cast<microseconds>(steady_clock::now().time_since_epoch()).count());
}
// The set s3_present opened is handed to the following s3_start instead of parsing it again
std::mutex probe_lock;
std::string probe_base, probe_stamp;
std::unique_ptr<spike3_set> probe_set;

std::string file_stamp(const std::string &path)
{
	std::error_code ec;
	const uint64_t size = std::filesystem::file_size(path, ec);
	if (ec) return {};
	const auto time = std::filesystem::last_write_time(path, ec);
	if (ec) return {};
	return std::to_string(size) + ":" + std::to_string(static_cast<long long>(time.time_since_epoch().count()));
}

bool matches(const uint8_t *data, size_t size, const profile &p)
{
	if (!data || !size) return false;
	uint8_t hash[32];
	spike2_crypto::sha256(data, size, hash);
	const char digits[] = "0123456789abcdef";
	std::string digest;
	digest.reserve(64);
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
	if (std::filesystem::is_directory(base, ec)) {
		std::lock_guard<std::mutex> lock(probe_lock);
		probe_set.reset();
		probe_base.clear();
		probe_stamp.clear();
		return std::filesystem::is_regular_file(base + "/games/" + p->folder + "/game", ec) ? 1 : 0;
	}
	const std::string game = std::string("/games/") + p->folder + "/game";
	const std::string stamp = file_stamp(base);
	{
		std::lock_guard<std::mutex> lock(probe_lock);
		if (probe_set && probe_base == base && (stamp.empty() || probe_stamp == stamp)) return probe_set->is_file(game) ? 1 : 0;
		probe_set.reset();
		probe_base.clear();
		probe_stamp.clear();
	}
	auto zip = std::make_unique<spike3_set>();
	std::string error;
	if (!zip->open(base, error) || !zip->is_file(game)) return 0;
	std::lock_guard<std::mutex> lock(probe_lock);
	probe_set = std::move(zip);
	probe_base = base;
	probe_stamp = stamp;
	return 1;
} catch (const std::exception &) { return 0; }

int s3_start(const char *set, const char *root, const uint8_t *nv, unsigned size, void (*log_line)(const char *),
	uint8_t *lcd_surface, unsigned lcd_stride)
try {
	if (active) return 0;
	std::string base;
	const auto *p = resolve(set, root, base);
	if (!p) { log_line("Missing SPIKE 3 ROM set (folder or zip) or SPIKE3_IMAGES"); return 0; }
	auto owned = std::make_unique<session>();
	session &s = *owned;
	s.log = log_line;
	if (const char *path = std::getenv("SPIKE3_INPUT_TRACE"); path && *path) {
		s.input_trace.open(path, std::ios::out | std::ios::trunc);
		s.input_trace_enabled = s.input_trace.is_open();
		if (const char *list = std::getenv("SPIKE3_INPUT_TRACE_SWITCHES"); list && *list) {
			const char *p = list;
			while (*p) {
				while (*p == ',' || *p == ' ') p++;
				if (!*p) break;
				char *end = nullptr;
				const long v = std::strtol(p, &end, 10);
				if (end == p) break;
				s.input_trace_switches.push_back(int(v));
				p = end;
			}
		}
	}
	const std::string game = std::string("/games/") + p->folder + "/game";
	std::error_code ec;
	const bool folder = std::filesystem::is_directory(base, ec);
	const uint8_t *program_data = nullptr;
	size_t program_size = 0;
	if (folder) {
		{
			std::lock_guard<std::mutex> lock(probe_lock);
			probe_set.reset();
			probe_base.clear();
			probe_stamp.clear();
		}
		s.game_bytes = spike3_root::read_host_file(base + game);
		if (s.game_bytes.empty() || !matches(s.game_bytes.data(), s.game_bytes.size(), *p)) { log_line("Missing game or executable hash mismatch"); return 0; }
		program_data = s.game_bytes.data();
		program_size = s.game_bytes.size();
	} else {
		const std::string stamp = file_stamp(base);
		{
			std::lock_guard<std::mutex> lock(probe_lock);
			if (probe_set && probe_base == base && (stamp.empty() || probe_stamp == stamp)) {
				s.set = std::move(probe_set);
				probe_base.clear();
				probe_stamp.clear();
			} else {
				probe_set.reset();
				probe_base.clear();
				probe_stamp.clear();
			}
		}
		if (!s.set) {
			std::string error;
			s.set = std::make_unique<spike3_set>();
			if (!s.set->open(base, error)) { log_line(error.c_str()); return 0; }
		}
		if (!s.set->view(game, program_data, program_size) || !matches(program_data, program_size, *p)) {
			log_line("Missing game or executable hash mismatch");
			return 0;
		}
	}
	if (!*p->digest) log_line("No executable hash available for this release. Version unverified.");
	if (!s.mem.ok()) { log_line("Guest address space unavailable"); return 0; }
	spike3_machine::config board;
	spike3_linux::config cfg;
	spike3_root::configure(board, cfg, base, p->folder, game, "000000", p->version, folder ? nullptr : s.set.get());
	cfg.program_data = program_data;
	cfg.program_size = program_size;
	board.boards = spike3_titles::boards_for(p->folder, p->large, p->version);
	cfg.log = board.log = [log_line](const std::string &msg) { log_line(msg.c_str()); };
	board.display.lcd_width = S3_WIDTH;
	board.display.lcd_height = S3_HEIGHT;
	board.display.bgra = true;
	if (lcd_surface && lcd_stride >= unsigned(S3_WIDTH) * 4) {
		s.lcd_direct = true;
		s.lcd_surface = lcd_surface;
		board.display.lcd_storage = std::span<uint8_t>(lcd_surface, size_t(lcd_stride) * S3_HEIGHT);
		board.display.lcd_stride = lcd_stride;
	} else {
		s.lcd_direct = false;
		s.lcd_surface = nullptr;
		s.pixels.resize(S3_WIDTH * S3_HEIGHT * 4);
		board.display.lcd_storage = s.pixels;
		board.display.lcd_stride = 0;
	}
	board.display.gl_dir = angle();
	board.display.want_frame = [](uint64_t, uint64_t) { return true; };
	board.display.on_frame = [&s](const uint8_t *, uint32_t w, uint32_t h, uint64_t, uint64_t) {
		if (w == S3_WIDTH && h == S3_HEIGHT) ++s.sequence;
	};
	if (board.secondary_width && board.secondary_height) {
		// Direct scaled BGRA surface for the Playfield LCD, with PinMAME-like row padding (16 pixels
		// on each side, as its 32-bit screen bitmap has). libpinmame reads this surface directly.
		// It is allocated once here, before `active` is published and emulation starts; nothing changes
		// it during the session, so the callback's pointer stays valid until s3_stop().
		s.lcd2_stride = (S3_WIDTH2 + 2 * 16) * 4;
		s.lcd2_size = size_t(s.lcd2_stride) * S3_HEIGHT2;
		s.lcd2_surface = std::make_unique<uint8_t[]>(s.lcd2_size);
		s.lcd2_direct = true;
		board.display.secondary_lcd_width = S3_WIDTH2;
		board.display.secondary_lcd_height = S3_HEIGHT2;
		board.display.secondary_lcd_stride = s.lcd2_stride;
		board.display.secondary_lcd_storage = std::span<uint8_t>(s.lcd2_surface.get(), s.lcd2_size);
		board.display.on_secondary_frame = [&s](const uint8_t *, uint32_t w, uint32_t h, uint64_t, uint64_t) {
			if (w == S3_WIDTH2 && h == S3_HEIGHT2) ++s.sequence2;
		};
	} else {
		s.lcd2_direct = false;
		s.lcd2_stride = 0;
	}
	s.board.start(board);
	s.board.outputs().set_game_held(board.game_held);
	s.board.outputs().pokemon_servos = !std::strcmp(p->folder, "pokemon_le");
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
	s.cpu.set_blocks(pending_blocks.data(), pending_blocks.size());
	pending_blocks.clear();
	pending_blocks.shrink_to_fit();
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
	if (!s.board.graphics().drawing()) { log_line("ANGLE unavailable. Set SPIKE3_ANGLE."); return 0; }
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

void s3_set_blocks(const unsigned char *data, unsigned size)
{
	pending_blocks.clear();
	if (data && size) pending_blocks.assign(data, data + size);
}

unsigned s3_blocks(unsigned char *dst, unsigned capacity)
{
	if (!active) return 0;
	const std::vector<uint8_t> block = active->cpu.blocks();
	if (dst && block.size() <= capacity) std::memcpy(dst, block.data(), block.size());
	return unsigned(block.size());
}

int s3_blocks_settled(void)
{
	return active && active->cpu.warm_settled() ? 1 : 0;
}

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

void s3_input_edge(int sw_no, int closed)
{
	if (!active || active->stopped) return;
	input_edge e{ sw_no, closed != 0, host_wall_us() };
	std::lock_guard<std::mutex> lock(active->input_lock);
	if (active->input_edges.size() >= 65536) active->input_edges.pop_front();
	active->input_edges.push_back(e);
	if (active->input_trace_enabled)
		active->trace("E " + std::to_string(e.wall_us) + " " + std::to_string(e.sw) + " " + (e.closed ? "1" : "0"));
}

void s3_io(int (*read_switch)(int), const uint8_t *snapshot, unsigned snapshot_len,
	uint8_t *sol, unsigned nsol, uint8_t *lamp, unsigned nlamp)
{
	std::memset(sol, 0, nsol);
	if (lamp) std::memset(lamp, 0, nlamp);
	if (!active || active->stopped) return;
	auto &s = *active;
	const uint64_t now = s.os.now_ns();
	const spike3_inventory &inv = s.board.inventory();
	std::deque<input_edge> incoming;
	{
		std::lock_guard<std::mutex> lock(s.input_lock);
		incoming.swap(s.input_edges);
	}
	if (inv.switches.empty()) {
		s.input_switches.clear();
		s.input_inventory_size = 0;
	} else {
		if (s.input_inventory_size != inv.switches.size()) {
			s.input_switches.clear();
			for (const auto &sw : inv.switches) s.input_switches.emplace(int(sw.manual_id), input_switch{});
			s.input_inventory_size = inv.switches.size();
		}
		auto log_apply = [&](int id, bool closed) {
			if (s.input_trace_enabled)
				s.trace("A " + std::to_string(host_wall_us()) + " " + std::to_string(id) + " " + (closed ? "1" : "0"));
			// Optional trough diagnostics (switches 15-20), enabled with SPIKE3_TROUGH_LOG=1.
			static const bool trough_log = [] {
				const char *v = std::getenv("SPIKE3_TROUGH_LOG");
				return v && *v && v[0] != '0';
			}();
			if (trough_log && id >= 15 && id <= 20) {
				char text[128];
				snprintf(text, sizeof(text), "trough guest switch sw=%d closed=%d at_ns=%llu", id, closed ? 1 : 0, (unsigned long long)now);
				if (s.log) s.log(text);
			}
		};
		for (const input_edge &e : incoming) {
			auto it = s.input_switches.find(e.sw);
			if (it == s.input_switches.end()) continue;
			auto &pending = it->second.pending;
			if (pending.size() >= 4096) pending.pop_front();
			pending.push_back(e);
		}
		for (auto &entry : s.input_switches) {
			input_switch &st = entry.second;
			const bool live = read_switch && read_switch(entry.first) != 0;
			if (st.hold_until_ns && now < st.hold_until_ns) continue;
			st.hold_until_ns = 0;
			while (!st.pending.empty() && st.pending.front().closed == st.presented) st.pending.pop_front();
			bool applied = false;
			if (!st.pending.empty()) {
				input_edge e = std::move(st.pending.front());
				st.pending.pop_front();
				if (e.closed != st.presented) {
					st.presented = e.closed;
					applied = true;
					log_apply(entry.first, st.presented);
				}
				if (!st.pending.empty()) {
					uint64_t dur_us = st.pending.front().wall_us > e.wall_us ? st.pending.front().wall_us - e.wall_us : 0;
					if (dur_us < 1000) dur_us = 1000;
					if (dur_us > 250000) dur_us = 250000;
					st.hold_until_ns = now + dur_us * 1000ull;
				}
			}
			if (!applied && st.pending.empty() && live != st.presented) {
				st.presented = live;
				log_apply(entry.first, live);
			}
		}
		for (const auto &sw : inv.switches) {
			auto it = s.input_switches.find(int(sw.manual_id));
			const bool closed = it != s.input_switches.end() ? it->second.presented : (read_switch && read_switch(sw.manual_id) != 0);
			s.board.set_switch(uint8_t(sw.node), uint8_t(sw.bit), closed, now);
		}
	}
	if (s.input_trace_enabled && !s.input_trace_switches.empty()) {
		const uint64_t wall = host_wall_us();
		std::string line = "T " + std::to_string(++s.input_trace_tick) + " " + std::to_string(now) + " " +
			std::to_string(wall) + " ";
		static const char digits[] = "0123456789abcdef";
		if (snapshot) {
			for (unsigned i = 0; i < 16; i++) {
				const uint8_t byte = i < snapshot_len ? snapshot[i] : 0;
				line += digits[byte >> 4];
				line += digits[byte & 15];
			}
		} else line += std::string(32, '0');
		for (int id : s.input_trace_switches) {
			const bool live = read_switch && read_switch(id) != 0;
			auto it = s.input_switches.find(id);
			const bool presented = it != s.input_switches.end() ? it->second.presented : live;
			line += ' ';
			line += std::to_string(id);
			line += live ? ":1:" : ":0:";
			line += presented ? '1' : '0';
		}
		s.trace(line);
	}
	s.board.outputs().sample(now, sol, nsol, lamp, nlamp);
}

unsigned s3_take_dirty_lamps(uint16_t *ids, uint8_t *values, unsigned capacity)
{
	if (!active || active->stopped) return 0;
	return active->board.outputs().take_dirty_lamps(ids, values, capacity);
}

const uint8_t *s3_lcd(unsigned *sequence)
{
	*sequence = active ? active->sequence : 0;
	if (!*sequence) return nullptr;
	return active->lcd_direct ? active->lcd_surface : active->pixels.data();
}

int s3_lcd_direct(void)
{
	return active && active->lcd_direct ? 1 : 0;
}

const uint8_t *s3_lcd1(unsigned *sequence)
{
	*sequence = active && active->lcd2_direct ? active->sequence2 : 0;
	return *sequence ? active->lcd2_surface.get() : nullptr;
}

int s3_lcd1_direct(void)
{
	return active && active->lcd2_direct ? 1 : 0;
}

unsigned s3_lcd1_stride(void)
{
	return active && active->lcd2_direct ? active->lcd2_stride : 0;
}

void s3_audio(int16_t **channels, int frames)
{
	for (int c = 0; c < 2; ++c) std::fill_n(channels[c], frames, 0);
	if (!active || active->stopped) return;
	active->board.audio().mix(channels, frames);
}
