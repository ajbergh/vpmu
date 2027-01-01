// license:BSD-3-Clause

#include "spike3_root.h"
#include "spike3_profiles.h"
#include "spike3_set.h"

#include "spike3_paths.h"
#include <cstdio>
#include <filesystem>

namespace spike3_root {

std::vector<uint8_t> read_host_file(const std::string &path)
{
	std::vector<uint8_t> out;
	if (FILE *f = spike3_paths::open(path, "rb")) {
		std::fseek(f, 0, SEEK_END);
		const long n = std::ftell(f);
		std::fseek(f, 0, SEEK_SET);
		out.resize(size_t(n > 0 ? n : 0));
		if (n > 0 && std::fread(out.data(), 1, out.size(), f) != out.size()) out.clear();
		std::fclose(f);
	}
	return out;
}

void configure(spike3_machine::config &mcfg, spike3_linux::config &cfg, const std::string &root,
	const std::string &title, const std::string &game, const std::string &hostname,
	const std::string &version, const spike3_set *set)
{
	if (set) {
		// A self-contained stored zip set: its entries are the root filesystem's paths
		// (games/<folder>/..., lib/..., usr/...), which the guest sees by their absolute paths.
		const std::string game_guest = "/games/" + title;
		mcfg.read_file = [set, game_guest](const std::string &name, std::vector<uint8_t> &out) {
			return set->read(game_guest + "/" + name, out);
		};
		mcfg.read_guest_file = [set, title](const std::string &path, std::vector<uint8_t> &out) {
			if (path.find("..") != std::string::npos || path.find_first_of(":\\") != std::string::npos) return false;
			if (!path.empty() && path[0] == '/') return set->read(path, out) || set->read("/games" + path, out);
			std::string rel = path;
			while (rel.rfind("./", 0) == 0) rel = rel.substr(2);
			return set->read("/games/" + title + "/" + rel, out) || set->read("/" + rel, out);
		};
		mcfg.list_game_files = [set, game_guest]() { return set->list(game_guest); };
		cfg.root.clear();
		for (const auto &e : set->entries())
			cfg.files.push_back({ spike3_set::guest_path(e.name), e.data, e.size, e.resolve, e.end });
	} else {
	const std::string game_dir = root + "/games/" + title;
	mcfg.read_file = [game_dir](const std::string &name, std::vector<uint8_t> &out) { out = read_host_file(game_dir + "/" + name); return !out.empty(); };
	// any file of the machine by the path the game gives: the clips are "./assets/lcd/..." below the title's folder
	mcfg.read_guest_file = [root, title](const std::string &path, std::vector<uint8_t> &out) {
		// A guest asset name must stay under the extracted root.
		if (path.find("..") != std::string::npos || path.find_first_of(":\\\\") != std::string::npos) return false;
		auto attempt = [&](const std::string &candidate) { if (out.empty()) out = read_host_file(candidate); return !out.empty(); };
		if (!path.empty() && path[0] == '/') return attempt(root + path) || attempt(root + "/games" + path);
		std::string rel = path;
		while (rel.rfind("./", 0) == 0) rel = rel.substr(2);
		return attempt(root + "/games/" + title + "/" + rel) || attempt(root + "/" + rel);
	};
	mcfg.list_game_files = [game_dir]() {
		std::vector<std::string> names;
		std::error_code ec;
		for (const auto &e : std::filesystem::directory_iterator(spike3_paths::from_utf8(game_dir), ec)) names.push_back(spike3_paths::to_utf8(e.path().filename()));
		return names;
	};
	cfg.root = root;
	}
	// the title's boards (slot, chip, firmware family): what its cabinet holds (spike3_titles.h)
	mcfg.boards = spike3_titles::boards_for(title, false, version);
	// the profile's rest and held-driver facts (spike3_profiles.h)
	const spike3_profiles::facts &facts = spike3_profiles::for_set(title, version);
	mcfg.rest_closed = facts.rest_closed;
	mcfg.game_held = facts.game_held;
	mcfg.folder = title;
	mcfg.version = version;
	mcfg.secondary_width = facts.secondary_width;
	mcfg.secondary_height = facts.secondary_height;
	mcfg.secondary_mirrored = facts.secondary_mirrored;
	cfg.executable = game;
	cfg.directory = "/games";
	cfg.environment = {
		"HOME=/tmp/kiki/home", "PATH=/bin:/usr/bin", "LD_LIBRARY_PATH=/usr/lib64:/usr/lib:/lib64:/lib",
		"HOSTNAME=" + hostname, "GAMES_PATH=/games", "GAME=/games/game", "CONAGENT=/games/conagent",
		"BOOT_DISPLAY=/games/spike3/bin/boot_display", "DPRINT=/games/spike3/bin/dprint",
		"SPIKE_MENU_PATH=/games/spike3/spike_menu", "OS_UPDATE_PATH=/connectivity/os_update",
		"DOWNLOADED_SPK_PATH=/connectivity/update", "DOWNLOADED_SPK_AVAILABLE=/connectivity/update/UPDATE_REQUESTED",
		"MACHINE_REBOOTS_PATH=/connectivity/machine_reboots", "CORE_FILE_PATH=/connectivity/dump/cores",
		"GAMES_RESTARTS_PATH=/tmp/game_restarts", "CONNECTIVITY_CACHE_CLEARED=/tmp/connectivity_cache_cleared",
	};
	cfg.directories = { "/tmp", "/run", "/dev/shm", "/data", "/connectivity", "/var/tmp", "/tmp/kiki/home" };
	if (set) for (const std::string &d : set->directories()) cfg.directories.push_back(d);
}

} // namespace spike3_root
