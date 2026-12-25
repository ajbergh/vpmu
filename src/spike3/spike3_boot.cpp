// license:BSD-3-Clause

// PinMAME Spike 3 subsystem - the standalone bring-up harness
//
//     spike3boot --root <extracted root, with the title's folder under games/> [--game /games/<name>/game]
//                [--seconds <s>] [--trace] [--trace-hle] [--hostname <name>]
//
// Runs the game program for the given emulated time and reports where its threads stand and what it
// asked of the machine's devices.

#include "spike3_cpu.h"
#include "spike3_linux.h"
#include "spike3_memory.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>

namespace {

// The devices as they are so far: none answers, and every /dev node the game opens is listed
class bring_up_devices final : public spike3_devices
{
public:
	std::map<std::string, uint64_t> opened_count;
	bool claims(const std::string &path) const override { (void)path; return false; }
	bool absent(const std::string &path) const override { (void)path; return false; }
	void opened(const std::string &path) override { opened_count[path]++; }
};

} // namespace

int main(int argc, char **argv)
{
	std::string root, game, hostname = "000000";
	double seconds = 10;
	bool trace = false, trace_hle = false;
	for (int i = 1; i < argc; i++) {
		const std::string a = argv[i];
		auto next = [&]() -> std::string { return i + 1 < argc ? argv[++i] : std::string(); };
		if (a == "--root") root = next();
		else if (a == "--game") game = next();
		else if (a == "--seconds") seconds = std::atof(next().c_str());
		else if (a == "--hostname") hostname = next();
		else if (a == "--trace") trace = true;
		else if (a == "--trace-hle") trace_hle = true;
		else { std::fprintf(stderr, "unknown option %s\n", a.c_str()); return 2; }
	}
	if (root.empty()) { std::fprintf(stderr, "spike3boot --root <dir> [--game <guest path>] [--seconds N] [--trace] [--trace-hle]\n"); return 2; }
	if (game.empty()) game = "/games/game";

	spike3_memory mem;
	if (!mem.ok()) { std::fprintf(stderr, "the host would not reserve the guest's address space\n"); return 1; }
	spike3_cpu cpu(mem);
	spike3_linux os(cpu, mem);
	bring_up_devices devices;

	spike3_linux::config cfg;
	cfg.root = root;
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
	cfg.trace = trace;
	cfg.trace_hle = trace_hle;
	cfg.devices = &devices;
	cfg.log = [](const std::string &line) { std::fprintf(stderr, "[spike3] %s\n", line.c_str()); };

	std::string error;
	if (!os.start(cfg, error)) { std::fprintf(stderr, "start: %s\n", error.c_str()); return 1; }

	const auto began = std::chrono::steady_clock::now();
	const uint64_t slice = cfg.clock_hz / 100; // 10 ms of emulated time
	uint64_t total = 0;
	const uint64_t limit = uint64_t(seconds * double(cfg.clock_hz));
	while (os.state() == spike3_linux::status::running && total < limit) {
		os.run(int64_t(slice));
		total += slice;
	}
	const double wall = std::chrono::duration<double>(std::chrono::steady_clock::now() - began).count();
	std::fprintf(stderr, "[spike3] %s after %.1f s of emulated time in %.1f s (%llu system calls)\n",
		os.state() == spike3_linux::status::running ? "still running" : ("stopped: " + os.stop_reason()).c_str(),
		double(total) / double(cfg.clock_hz), wall, (unsigned long long)os.syscall_count());
	std::fprintf(stderr, "%s\n", os.thread_summary().c_str());
	std::fprintf(stderr, "%s\n", os.device_summary().c_str());
	for (const auto &d : devices.opened_count) std::fprintf(stderr, "device %s opened %llu\n", d.first.c_str(), (unsigned long long)d.second);
	return os.state() == spike3_linux::status::running ? 0 : 1;
}
