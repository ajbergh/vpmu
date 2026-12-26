// license:BSD-3-Clause

// PinMAME Spike 3 subsystem - the standalone bring-up harness
//
//     spike3boot --root <extracted root, with the title's folder under games/> [--game /games/<name>/game]
//                [--seconds <s>] [--trace] [--trace-hle] [--hostname <name>]
//                [--gl <ANGLE directory> [--frames <directory>] [--frame-ms <ms>]] [--wav <file>]
//                [--rest] [--serve] [--press <slot>:<input>[@<seconds>[:<hold_ms>]],...]
//
// Runs the game program for the given emulated time and reports where its threads stand and what it
// asked of the machine's devices. With --gl the LCD is drawn (ANGLE's libEGL and libGLESv2 from that
// directory), and --frames saves what it shows as PNG files, one every --frame-ms of emulated time
// (1000 by default). --wav saves the sound the card played (stereo S16, 44.1 kHz, the amplifier's gain) as
// a WAV file. --press closes a board's switch (its node slot and input number, the board's poll: input p is byte
// p/8, bit p%8; slot 0 is the CPU board's own inputs, the SPI channel 0) from the given second of emulated time
// for hold_ms (300 by default), then opens it: e.g. Transformers' Left Coin 1:16 and Start Button 1:11.

#include "spike3_cpu.h"
#include "spike3_devices.h"
#include "spike3_linux.h"
#include "spike3_memory.h"
#include "spike3_patches.h"
#include "spike3_png.h"
#include "spike3_titles.h"

#include <chrono>
#include <filesystem>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>

#if defined(_WIN32)
#define NOMINMAX
#include <windows.h>
#include <mmsystem.h>
#if defined(_MSC_VER)
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "winmm.lib")
#endif
#endif

#include <thread>

namespace {

std::vector<uint8_t> read_host_file(const std::string &path)
{
	std::vector<uint8_t> out;
	if (FILE *f = std::fopen(path.c_str(), "rb")) {
		std::fseek(f, 0, SEEK_END);
		const long n = std::ftell(f);
		std::fseek(f, 0, SEEK_SET);
		out.resize(size_t(n > 0 ? n : 0));
		if (n > 0 && std::fread(out.data(), 1, out.size(), f) != out.size()) out.clear();
		std::fclose(f);
	}
	return out;
}

// A scripted switch: closes at `at` seconds of emulated time for `hold` ms
struct press { int slot = 0, input = 0; double at = 0; int hold = 300; bool down = false, up = false; };

// "slot:input[@seconds[:hold_ms]]" items, comma separated
std::vector<press> parse_presses(const std::string &text)
{
	std::vector<press> out;
	size_t at = 0;
	while (at < text.size()) {
		size_t comma = text.find(',', at);
		if (comma == std::string::npos) comma = text.size();
		const std::string item = text.substr(at, comma - at);
		at = comma + 1;
		press p;
		unsigned s = 0, i = 0, h = 300;
		double t = 20;
		if (std::sscanf(item.c_str(), "%u:%u@%lf:%u", &s, &i, &t, &h) >= 3 || std::sscanf(item.c_str(), "%u:%u", &s, &i) == 2) {
			p.slot = int(s); p.input = int(i); p.at = t; p.hold = int(h);
			out.push_back(p);
		} else {
			std::fprintf(stderr, "spike3boot: --press: \"%s\" is not slot:input[@seconds[:hold_ms]]\n", item.c_str());
		}
	}
	return out;
}

// A WAV of the card's samples: stereo, 16-bit PCM, 44.1 kHz
bool write_wav(const std::string &path, const std::vector<int16_t> &samples)
{
	FILE *f = std::fopen(path.c_str(), "wb");
	if (!f) return false;
	const uint32_t bytes = uint32_t(samples.size() * 2), rate = 44100;
	auto u32 = [&](uint32_t v) { std::fwrite(&v, 1, 4, f); };
	auto u16 = [&](uint16_t v) { std::fwrite(&v, 1, 2, f); };
	std::fwrite("RIFF", 1, 4, f); u32(36 + bytes); std::fwrite("WAVEfmt ", 1, 8, f);
	u32(16); u16(1); u16(2); u32(rate); u32(rate * 4); u16(4); u16(16);
	std::fwrite("data", 1, 4, f); u32(bytes);
	if (bytes) std::fwrite(samples.data(), 1, bytes, f);
	std::fclose(f);
	return true;
}

#if defined(_WIN32)

// A plain Win32 window showing the LCD's latest frame, scaled to fit it: with display_config::bgra the
// frame comes back as 0x00RRGGBB words, which is a 32-bit BI_RGB DIB
class frame_window
{
public:
	bool open(const std::string &title)
	{
		WNDCLASSW wc{};
		wc.lpfnWndProc = &frame_window::proc;
		wc.hInstance = GetModuleHandleW(nullptr);
		wc.lpszClassName = L"Spike3LcdWindow";
		wc.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512)); // IDC_ARROW
		RegisterClassW(&wc);
		RECT r{ 0, 0, 960, 540 };
		AdjustWindowRect(&r, WS_OVERLAPPEDWINDOW & ~(WS_THICKFRAME | WS_MAXIMIZEBOX), FALSE);
		m_hwnd = CreateWindowExW(0, wc.lpszClassName, widen(title).c_str(),
			WS_OVERLAPPEDWINDOW & ~(WS_THICKFRAME | WS_MAXIMIZEBOX), CW_USEDEFAULT, CW_USEDEFAULT,
			r.right - r.left, r.bottom - r.top, nullptr, nullptr, wc.hInstance, this);
		if (!m_hwnd) return false;
		ShowWindow(m_hwnd, SW_SHOWNORMAL);
		UpdateWindow(m_hwnd);
		return true;
	}
	HWND handle() const { return m_hwnd; }
	void update(const uint8_t *pixels, uint32_t width, uint32_t height)
	{
		m_width = width;
		m_height = height;
		m_pixels.assign(pixels, pixels + size_t(width) * height * 4);
		draw();
	}
	void pump()
	{
		MSG msg;
		while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
			if (msg.message == WM_QUIT) m_closed = true;
			TranslateMessage(&msg);
			DispatchMessageW(&msg);
		}
	}
	bool closed() const { return m_closed; }
	~frame_window() { if (m_hwnd) DestroyWindow(m_hwnd); }

private:
	static std::wstring widen(const std::string &s) { return std::wstring(s.begin(), s.end()); }
	void draw()
	{
		if (!m_hwnd || m_pixels.empty()) return;
		RECT rc{};
		GetClientRect(m_hwnd, &rc);
		const int cw = rc.right - rc.left, ch = rc.bottom - rc.top;
		if (cw <= 0 || ch <= 0) return;
		BITMAPINFO bmi{};
		bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
		bmi.bmiHeader.biWidth = int(m_width);
		bmi.bmiHeader.biHeight = -int(m_height); // top row first
		bmi.bmiHeader.biPlanes = 1;
		bmi.bmiHeader.biBitCount = 32;
		bmi.bmiHeader.biCompression = BI_RGB;
		HDC dc = GetDC(m_hwnd);
		SetStretchBltMode(dc, COLORONCOLOR); // 1920x1080 into 960x540: every other pixel, cheap
		StretchDIBits(dc, 0, 0, cw, ch, 0, 0, int(m_width), int(m_height), m_pixels.data(), &bmi, DIB_RGB_COLORS, SRCCOPY);
		ReleaseDC(m_hwnd, dc);
	}
	static LRESULT CALLBACK proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
	{
		frame_window *self = nullptr;
		if (msg == WM_NCCREATE) {
			self = static_cast<frame_window *>(reinterpret_cast<CREATESTRUCTW *>(lp)->lpCreateParams);
			SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
			self->m_hwnd = hwnd;
		} else {
			self = reinterpret_cast<frame_window *>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
		}
		switch (msg) {
		case WM_ERASEBKGND:
			return 1;
		case WM_PAINT: {
			PAINTSTRUCT ps;
			BeginPaint(hwnd, &ps);
			if (self) self->draw();
			EndPaint(hwnd, &ps);
			return 0;
		}
		case WM_CLOSE:
			if (self) self->m_closed = true;
			return 0;
		case WM_DESTROY:
			PostQuitMessage(0);
			return 0;
		default:
			break;
		}
		return DefWindowProcW(hwnd, msg, wp, lp);
	}
	HWND m_hwnd = nullptr;
	std::vector<uint8_t> m_pixels;
	uint32_t m_width = 0, m_height = 0;
	bool m_closed = false;
};

// Submit stereo PCM in 10 ms blocks. Keep enough for the guest's 40 ms writes,
// with a hard limit on both device and pending audio after host stalls.
class audio_out
{
public:
	static constexpr size_t BUFFERS = 10, FRAMES = 441, SAMPLES = FRAMES * 2;
	bool open()
	{
		WAVEFORMATEX wf{};
		wf.wFormatTag = WAVE_FORMAT_PCM;
		wf.nChannels = 2;
		wf.nSamplesPerSec = 44100;
		wf.wBitsPerSample = 16;
		wf.nBlockAlign = 4;
		wf.nAvgBytesPerSec = 44100 * 4;
		if (waveOutOpen(&m_wo, WAVE_MAPPER, &wf, 0, 0, CALLBACK_NULL) != MMSYSERR_NOERROR) return false;
		m_data.resize(BUFFERS);
		m_headers.resize(BUFFERS);
		m_busy.assign(BUFFERS, false);
		for (size_t i = 0; i < BUFFERS; i++) m_data[i].resize(SAMPLES);
		return true;
	}
	void push(const std::vector<int16_t> &samples)
	{
		if (!m_wo) return;
		m_pending.insert(m_pending.end(), samples.begin(), samples.end());
		if (m_pending.size() > BUFFERS * SAMPLES) {
			const size_t excess = m_pending.size() - BUFFERS * SAMPLES;
			dropped += excess / 2;
			m_pending.erase(m_pending.begin(), m_pending.begin() + excess);
		}
	}
	size_t gaps = 0, dropped = 0, queued = 0;
	void pump()
	{
		if (!m_wo) return;
		const size_t previous = queued;
		queued = 0;
		for (size_t i = 0; i < m_headers.size(); i++) {
			if (m_busy[i] && (m_headers[i].dwFlags & WHDR_DONE)) {
				waveOutUnprepareHeader(m_wo, &m_headers[i], sizeof(WAVEHDR));
				m_busy[i] = false;
			}
			if (m_busy[i]) queued++;
		}
		if (!queued && previous) gaps++;
		if (!queued && m_pending.size() < 8 * SAMPLES) return;
		for (size_t i = 0; i < m_headers.size() && m_pending.size() >= SAMPLES; i++) {
			if (m_busy[i]) continue;
			std::copy(m_pending.begin(), m_pending.begin() + SAMPLES, m_data[i].begin());
			m_pending.erase(m_pending.begin(), m_pending.begin() + SAMPLES);
			WAVEHDR &h = m_headers[i];
			h = {};
			h.lpData = reinterpret_cast<LPSTR>(m_data[i].data());
			h.dwBufferLength = DWORD(SAMPLES * 2);
			if (waveOutPrepareHeader(m_wo, &h, sizeof(WAVEHDR)) != MMSYSERR_NOERROR) continue;
			if (waveOutWrite(m_wo, &h, sizeof(WAVEHDR)) == MMSYSERR_NOERROR) { m_busy[i] = true; queued++; }
			else waveOutUnprepareHeader(m_wo, &h, sizeof(WAVEHDR));
		}
	}
	void close()
	{
		if (!m_wo) return;
		waveOutReset(m_wo);
		for (size_t i = 0; i < m_headers.size(); i++)
			if (m_busy[i]) waveOutUnprepareHeader(m_wo, &m_headers[i], sizeof(WAVEHDR));
		waveOutClose(m_wo);
		m_wo = nullptr;
	}
	~audio_out() { close(); }

private:
	HWAVEOUT m_wo = nullptr;
	std::vector<std::vector<int16_t>> m_data;
	std::vector<WAVEHDR> m_headers;
	std::vector<bool> m_busy;
	std::vector<int16_t> m_pending;
};

#endif

} // namespace

// Standalone cabinet only. The ball at position 1 leaves first, then the remaining
// balls roll forward one position. Transit times are estimates in 10 ms slices.
struct ball_serve
{
	std::vector<uint16_t> trough;
	uint16_t lane = 0, jam = 0;
	int travel = 0, start_node = -1, start_bit = -1;
	bool occupied = false, armed = false;

	void setup(spike3_machine &machine)
	{
		std::map<std::string, uint16_t> pins;
		for (const auto &s : machine.inventory().switches) {
			pins[s.name] = s.manual_id;
			if (s.name == "Start Button" || s.name == "Start") {
				start_node = s.node;
				start_bit = s.bit;
			}
		}
		lane = pins["Shooter Lane"];
		jam = pins["Trough Jam"];
		while (uint16_t id = pins["Trough " + std::to_string(trough.size() + 1)])
			trough.push_back(id);
		if (!lane || trough.empty() || start_node < 0) {
			std::fprintf(stderr, "[spike3] serve unavailable: missing start, trough or shooter lane\n");
			return;
		}
		machine.outputs().on_pulse = [this](const std::string &name) {
			if (!armed) return; // AC/DC's boot test pulses the trough at about 12.6 s
			if (name == "Trough" && !travel && !occupied && !trough.empty()) travel = 1;
			if (name == "Auto Plunger" && occupied && !travel) travel = 31;
		};
	}

	void step(spike3_machine &machine, double now)
	{
		if (!travel) return;
		switch (travel++) {
		case 4:
			machine.set_switch_number(trough.front(), false);
			if (jam) machine.set_switch_number(jam, true);
			break;
		case 12:
			if (jam) machine.set_switch_number(jam, false);
			machine.set_switch_number(trough.back(), false);
			trough.pop_back();
			if (!trough.empty()) machine.set_switch_number(trough.front(), true);
			break;
		case 26:
		case 40:
			occupied = !occupied;
			machine.set_switch_number(lane, occupied);
			travel = 0;
			std::fprintf(stderr, "[spike3] serve: shooter lane %s at %.3f s, %zu in trough\n",
				occupied ? "closed" : "open", now, trough.size());
			break;
		}
	}
};

int main(int argc, char **argv)
{
	std::string root, game, hostname = "000000", gl_dir, frames, wav, press_text;
	double seconds = 10, frame_ms = 1000;
	bool serve = false, trace = false, trace_hle = false, devices = false, rest = false, diag = false, patch = false, window = false;
	for (int i = 1; i < argc; i++) {
		const std::string a = argv[i];
		auto next = [&]() -> std::string { return i + 1 < argc ? argv[++i] : std::string(); };
		if (a == "--root") root = next();
		else if (a == "--game") game = next();
		else if (a == "--seconds") seconds = std::atof(next().c_str());
		else if (a == "--hostname") hostname = next();
		else if (a == "--gl") gl_dir = next();
		else if (a == "--frames") frames = next();
		else if (a == "--frame-ms") frame_ms = std::atof(next().c_str());
		else if (a == "--wav") wav = next();
		else if (a == "--press") press_text = next();
		else if (a == "--trace") trace = true;
		else if (a == "--trace-hle") trace_hle = true;
		else if (a == "--devices") devices = true;
		else if (a == "--rest") rest = true;
		else if (a == "--serve") serve = rest = true;
		else if (a == "--diag") diag = true;
		else if (a == "--patch") patch = true;
		else if (a == "--window") window = true;
		else { std::fprintf(stderr, "unknown option %s\n", a.c_str()); return 2; }
	}
	if (root.empty()) { std::fprintf(stderr, "spike3boot --root <dir> [--game <guest path>] [--seconds N] [--trace] [--trace-hle]\n"); return 2; }
	if (game.empty()) game = "/games/game";

	spike3_memory mem;
	if (!mem.ok()) { std::fprintf(stderr, "the host would not reserve the guest's address space\n"); return 1; }
	spike3_cpu cpu(mem);
	spike3_linux os(cpu, mem);
#if defined(_WIN32)
	frame_window viewer; // the native window outlives the machine's EGL surface
#endif
	spike3_machine machine(mem);

	// the title's folder on the host, for the node firmware, the bridge's and the power board's images
	const std::string title = game.substr(game.find("/games/") == 0 ? 7 : 0, game.rfind('/') - (game.find("/games/") == 0 ? 7 : 0));
	const std::string game_dir = root + "/games/" + title;
	spike3_machine::config mcfg;
	mcfg.log = [](const std::string &line) { std::fprintf(stderr, "[spike3] %s\n", line.c_str()); };
	mcfg.read_file = [&](const std::string &name, std::vector<uint8_t> &out) { out = read_host_file(game_dir + "/" + name); return !out.empty(); };
	// any file of the machine by the path the game gives: the clips are "./assets/lcd/..." below the title's folder
	mcfg.read_guest_file = [&root, &title](const std::string &path, std::vector<uint8_t> &out) {
		auto attempt = [&](const std::string &candidate) { if (out.empty()) out = read_host_file(candidate); return !out.empty(); };
		if (!path.empty() && path[0] == '/') return attempt(root + path) || attempt(root + "/games" + path);
		std::string rel = path;
		while (rel.rfind("./", 0) == 0) rel = rel.substr(2);
		return attempt(root + "/games/" + title + "/" + rel) || attempt(root + "/" + rel);
	};
	mcfg.list_game_files = [&]() {
		std::vector<std::string> names;
		std::error_code ec;
		for (const auto &e : std::filesystem::directory_iterator(game_dir, ec)) names.push_back(e.path().filename().string());
		return names;
	};
	// the title's boards (slot, chip, firmware family): what its cabinet holds (spike3_titles.h)
	mcfg.boards = spike3_titles::boards_for(title);
	// the LCD: frames to PNG files, one every frame_ms of emulated time; or, with --window, every frame
	// in a window
	uint64_t next_frame_ns = 0, saved = 0;
	mcfg.display.gl_dir = gl_dir;
	mcfg.display.bgra = false;
	bool audio_live = false;
#if defined(_WIN32)
	audio_out sound_out;
	if (window) {
		if (!viewer.open("Spike 3 - " + title)) {
			std::fprintf(stderr, "[spike3] --window: the window could not be created\n");
			return 1;
		}
		mcfg.display.native_window = viewer.handle();
		mcfg.display.window_width = 960;
		mcfg.display.window_height = 540;
		mcfg.display.bgra = true; // 0x00RRGGBB words: a DIB
		mcfg.display.want_frame = [](uint64_t, uint64_t) { return true; };
		mcfg.display.on_frame = [&](const uint8_t *pixels, uint32_t w, uint32_t h, uint64_t, uint64_t) { viewer.update(pixels, w, h); };
		// the window mode plays the game's sound as it is made
		audio_live = sound_out.open();
		if (!audio_live) std::fprintf(stderr, "[spike3] --window: waveOut did not open; silent\n");
	}
#else
	if (window) {
		std::fprintf(stderr, "[spike3] --window is Windows only\n");
		return 2;
	}
#endif
	if (!window && !frames.empty()) {
		std::error_code ec;
		std::filesystem::create_directories(frames, ec);
		mcfg.display.want_frame = [&](uint64_t, uint64_t now_ns) { return now_ns >= next_frame_ns; };
		mcfg.display.on_frame = [&](const uint8_t *rgba, uint32_t w, uint32_t h, uint64_t frame, uint64_t now_ns) {
			const uint64_t every = uint64_t(frame_ms * 1e6);
			next_frame_ns = now_ns - now_ns % every + every;
			char name[64];
			std::snprintf(name, sizeof(name), "/lcd_%07.3f.png", double(now_ns) / 1e9);
			if (spike3_write_png(frames + name, rgba, w, h)) {
				saved++;
				std::fprintf(stderr, "[spike3] frame %llu (%ux%u) saved as %s%s\n", (unsigned long long)frame, w, h, frames.c_str(), name);
			}
		};
	}
	machine.start(mcfg);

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
	machine.configure(cfg);
	cfg.log = [](const std::string &line) { std::fprintf(stderr, "[spike3] %s\n", line.c_str()); };

	std::string error;
	if (!os.start(cfg, error)) { std::fprintf(stderr, "start: %s\n", error.c_str()); return 1; }
	if (patch) {
		const spike3_patch_report r = spike3_apply_title_patches(mem, title);
		std::fprintf(stderr, "[spike3] patches: %s: %d applied, %d already, %d refused%s%s\n",
			title.c_str(), r.applied, r.already, r.refused, r.refused ? ": " : "", r.detail.c_str());
	}

	const auto began = std::chrono::steady_clock::now();
#if defined(_WIN32)
	auto epoch = began, report = began;
	uint64_t previous_frames = 0;
	if (window) timeBeginPeriod(1);
#endif
	const uint64_t slice = cfg.clock_hz / 100; // 10 ms of emulated time
	uint64_t total = 0;
	const uint64_t limit = uint64_t(seconds * double(cfg.clock_hz));
	std::vector<int16_t> sound;
	std::vector<press> presses = parse_presses(press_text);
	bool rest_done = !rest;
	ball_serve balls;
	double next_diag = diag ? 6.0 : 1e30;
	auto diag_state = [&](double now_s) {
		// AC/DC Remastered 0.87.0's own start-readiness anchors (Kiki's STARTUP_READINESS.md):
		// boot_complete 0x45fd648, node flags 0x4678af0 / state 0x4678b88, factory bitmap through
		// 0x467bef0 (bit 2 CHECKED), mode flags through 0x886710, the event queue at 0x45fe6b0
		const uint64_t b = spike3_memory::PROGRAM_BASE;
		uint8_t boot = 0xff;
		uint32_t node_flags = 0xffffffff, node_state = 0xffffffff;
		uint64_t mode_pp = 0, fbits = 0;
		uint16_t mode_flags = 0xffff;
		mem.get(b + 0x45fd648ull, boot);
		mem.get(b + 0x4678af0ull, node_flags);
		mem.get(b + 0x4678b88ull, node_state);
		mem.get(b + 0x467bef0ull, fbits);
		mem.get(b + 0x886710ull, mode_pp);
		if (mode_pp) mem.get(mode_pp, mode_flags);
		uint8_t fb[9] = {};
		if (fbits) mem.read(fbits, fb, 9);
		uint64_t head = 0, current = 0, tail = 0;
		const uint64_t q = b + 0x45fe6b0ull;
		mem.get(q + 8, head);
		mem.get(q + 0x10, current);
		mem.get(q + 0x150, tail);
		std::string entries;
		uint64_t a = head;
		for (int k = 0; k < 40 && a; k++) {
			uint16_t id = 0, flags = 0;
			uint64_t next = 0;
			int32_t ticks = 0;
			mem.get(a + 0, id);
			mem.get(a + 2, flags);
			mem.get(a + 0xe8, next);
			mem.get(a + 0xf0, ticks);
			char e[80];
			std::snprintf(e, sizeof(e), " %02x%s(f%04x t%d)", unsigned(id), a == current ? "*" : "", unsigned(flags), int(ticks));
			entries += e;
			if (next == a) break;
			a = next;
		}
		// the game's switch array (0x460d3b0 -> array, 0x30 a record, state at +0x28): Start sw 81,
		// Left Coin sw 83, Trough 6 sw 29, Left Flipper EOS sw 25; and the derived channel-1 idle buffer
		uint64_t swap = 0, idle1 = 0;
		mem.get(b + 0x460d3b0ull, swap);
		mem.get(b + 0x460d668ull + 0xb0, idle1);
		char sws[160] = "";
		if (swap && swap - b < 0x10000000ull) {
			unsigned ids[] = { 81, 83, 29, 25, 34, 35, 36 };
			for (unsigned id : ids) {
				uint8_t st = 0xff;
				uint16_t edges = 0xffff;
				mem.get(swap + uint64_t(id) * 0x30 + 0x28, st);
				mem.get(swap + uint64_t(id) * 0x30 + 0x26, edges);
				char t[40];
				std::snprintf(t, sizeof(t), " sw%u=%02x/e%u", id, unsigned(st), unsigned(edges));
				strcat(sws, t);
			}
		}
		std::fprintf(stderr, "[spike3] state %.1f: boot %02x node_flags %08x node_state %08x mode %04x factory[%02x %02x %02x %02x] queue head %llx cur %llx tail %llx:%s | idle1 %llx%s\n",
			now_s, unsigned(boot), node_flags, node_state, unsigned(mode_flags), fb[0], fb[1], fb[2], fb[3],
			(unsigned long long)head, (unsigned long long)current, (unsigned long long)tail, entries.c_str(), (unsigned long long)idle1, sws);
	};
	while (os.state() == spike3_linux::status::running && total < limit) {
		os.run(int64_t(slice));
		total += slice;
		const double now_s = double(total) / double(cfg.clock_hz);
		// the device tables' pointers are relocated by the dynamic linker once the program starts: the
		// rest states come from them as soon as they read, well before the game's first switch poll
		if (!rest_done && now_s >= 0.5) {
			machine.load_inventory(os.program_end());
			if (machine.inventory().found) {
				machine.apply_rest_states();
				if (serve) balls.setup(machine);
				rest_done = true;
			}
		}
		if (serve) balls.step(machine, now_s);
		if (now_s >= next_diag) { diag_state(now_s); next_diag = now_s + 2.0; }
#if defined(_WIN32)
		if (window) {
			viewer.pump();
			if (viewer.closed()) break;
		}
#endif
		for (press &p : presses) {
			if (!p.down && now_s >= p.at) {
				if (serve && p.slot == balls.start_node && p.input == balls.start_bit) balls.armed = true;
				machine.set_switch(uint8_t(p.slot), uint8_t(p.input), true);
				p.down = true;
				std::fprintf(stderr, "[spike3] press: slot %d input %d closed at %.3f s\n", p.slot, p.input, now_s);
				if (diag) diag_state(now_s);
			}
			if (p.down && !p.up && now_s >= p.at + double(p.hold) / 1000.0) {
				machine.set_switch(uint8_t(p.slot), uint8_t(p.input), false);
				p.up = true;
				std::fprintf(stderr, "[spike3] press: slot %d input %d opened at %.3f s\n", p.slot, p.input, now_s);
				if (diag) diag_state(now_s);
			}
		}
		if (!wav.empty() || audio_live) {
			std::vector<int16_t> s = machine.audio().take();
#if defined(_WIN32)
			if (audio_live) sound_out.push(s);
#endif
			if (!wav.empty()) sound.insert(sound.end(), s.begin(), s.end());
		}
#if defined(_WIN32)
		if (audio_live) sound_out.pump();
		if (window) {
			using namespace std::chrono;
			const auto elapsed = duration_cast<steady_clock::duration>(duration<double>(now_s));
			const auto wall_now = steady_clock::now();
			// Pay the full wait when ahead. Never replay seconds of boot debt at turbo speed.
			if (wall_now > epoch + elapsed + milliseconds(50)) epoch = wall_now - elapsed;
			std::this_thread::sleep_until(epoch + elapsed);
			const double interval = duration<double>(wall_now - report).count();
			if (interval >= 2) {
				const auto frames = machine.graphics().delivered();
				std::fprintf(stderr, "[live] wall %.2f guest %.2f presented/s %.1f audio %zu ms empty %zu dropped %zu frames\n",
					duration<double>(wall_now - began).count(), duration<double>(elapsed).count(),
					double(frames - previous_frames) / interval, sound_out.queued * 10, sound_out.gaps, sound_out.dropped);
				previous_frames = frames;
				report = wall_now;
			}
		}
#endif
	}
	if (!wav.empty()) {
		const bool ok = write_wav(wav, sound);
		std::vector<int16_t> rest = machine.audio().take(); // what the last slice wrote
		std::fprintf(stderr, "[spike3] sound: %llu frames written at %u Hz (%.3f s of sound), amplifier %s, %s\n",
			(unsigned long long)machine.audio().frames_written(), machine.audio().rate(),
			double(machine.audio().frames_written()) / double(machine.audio().rate()), machine.audio().amplifier_text().c_str(),
			ok ? ("saved as " + wav).c_str() : "the WAV could not be written");
		(void)rest;
	}
	if (devices) {
		// the game's own device tables (its switches, drivers, lamps), by structure: a CSV on stdout,
		// kind,manual,name,node,bit,group,pos,type,sw_id,master_index
		if (!machine.inventory().found) machine.load_inventory(os.program_end());
		const spike3_inventory &inv = machine.inventory();
		std::printf("kind,manual,name,node,bit,group,pos,type,sw_id,master_index\n");
		for (const auto *list : { &inv.switches, &inv.drivers, &inv.lamps })
			for (const spike3_device_row &d : *list)
				std::printf("%s,%u,\"%s\",%d,%d,%u,%u,%u,%d,%u\n",
					d.kind == 1 ? "switch" : d.kind == 2 ? "driver" : "lamp", unsigned(d.manual_id), d.name.c_str(),
					d.node, d.bit, unsigned(d.group), unsigned(d.pos), unsigned(d.type), d.sw_id, unsigned(d.master_index));
		std::fprintf(stderr, "[spike3] devices: image ends 0x%llx; master %llu records at 0x%llx; switches %zu (at 0x%llx), drivers %zu (at 0x%llx), lamps %zu (at 0x%llx)%s\n",
			(unsigned long long)os.program_end(),
			(unsigned long long)inv.master_count, (unsigned long long)inv.master_base,
			inv.switches.size(), (unsigned long long)inv.class_base[1], inv.drivers.size(), (unsigned long long)inv.class_base[2],
			inv.lamps.size(), (unsigned long long)inv.class_base[3], inv.found ? "" : " (no master table found)");
	}
#if defined(_WIN32)
	if (window) timeEndPeriod(1);
#endif
	const double wall = std::chrono::duration<double>(std::chrono::steady_clock::now() - began).count();
	std::fprintf(stderr, "[spike3] %s after %.1f s of emulated time in %.1f s (%llu system calls)\n",
		os.state() == spike3_linux::status::running ? "still running" : ("stopped: " + os.stop_reason()).c_str(),
		double(total) / double(cfg.clock_hz), wall, (unsigned long long)os.syscall_count());
	std::fprintf(stderr, "%s\n", os.thread_summary().c_str());
	std::fprintf(stderr, "%s\n", os.device_summary().c_str());
	std::fprintf(stderr, "%s\n", machine.summary().c_str());
	std::fprintf(stderr, "[spike3] the game flipped %llu pictures to the panel (%.1f a second of emulated time), %llu saved\n",
		(unsigned long long)machine.graphics().frames(), double(machine.graphics().frames()) / (double(total) / double(cfg.clock_hz)), (unsigned long long)saved);
	return os.state() == spike3_linux::status::running ? 0 : 1;
}
