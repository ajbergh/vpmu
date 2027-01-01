// license:BSD-3-Clause

// PinMAME Spike 3 subsystem - the CPU board's devices: set-up and the /dev nodes. See spike3_devices.h
// The netbridge is in spike3_netbridge.cpp, the CPU board's SPI and I2C in spike3_cpuboard.cpp.

#include "spike3_devices.h"
#include "../spike2/spike2_crypto.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <functional>

namespace {
constexpr int64_t E_NODEV = 19, E_NOTTY = 25;
const char *const SERIAL_PATH = "/sys/firmware/devicetree/base/serial-number";

// zlib's CRC-32, which the netbridge computes over its image's sections in turn
uint32_t crc32_update(uint32_t crc, const uint8_t *p, size_t n)
{
	crc = ~crc;
	for (size_t i = 0; i < n; i++) {
		crc ^= p[i];
		for (int k = 0; k < 8; k++) crc = (crc >> 1) ^ (0xedb88320u & (0u - (crc & 1)));
	}
	return ~crc;
}

void read_version(const std::vector<uint8_t> &text, uint8_t out[3])
{
	unsigned a = 0, b = 0, c = 0;
	const std::string s(text.begin(), text.end());
	if (std::sscanf(s.c_str(), "%u.%u.%u", &a, &b, &c) == 3) { out[0] = uint8_t(a); out[1] = uint8_t(b); out[2] = uint8_t(c); }
}
} // anonymous namespace

uint32_t spike3_machine::netbridge_crc(const std::vector<uint8_t> &elf)
{
	if (elf.size() < 0x40 || std::memcmp(elf.data(), "\x7f" "ELF", 4) || elf[4] != 1) return 0;
	auto u16 = [&](size_t o) { uint16_t v = 0; if (o + 2 <= elf.size()) std::memcpy(&v, &elf[o], 2); return v; };
	auto u32 = [&](size_t o) { uint32_t v = 0; if (o + 4 <= elf.size()) std::memcpy(&v, &elf[o], 4); return v; };
	const uint32_t shoff = u32(32);
	const uint16_t shentsize = u16(46), shnum = u16(48), shstr = u16(50);
	if (!shoff || !shnum || shstr >= shnum) return 0;
	const uint32_t names = u32(shoff + size_t(shstr) * shentsize + 16);
	uint32_t crc = 0;
	for (const char *want : { ".text", ".rodata", ".binary_info" }) {
		for (uint16_t i = 0; i < shnum; i++) {
			const size_t sh = shoff + size_t(i) * shentsize;
			const uint32_t name = u32(sh);
			if (names + name >= elf.size() || std::strcmp(reinterpret_cast<const char *>(&elf[names + name]), want) != 0) continue;
			const uint32_t off = u32(sh + 16), size = u32(sh + 20);
			if (u32(sh + 4) != 8 && size_t(off) + size <= elf.size()) crc = crc32_update(crc, &elf[off], size);
			break;
		}
	}
	return crc;
}

void spike3_machine::start(const config &cfg)
{
	m_cfg = cfg;
	m_rx.clear();
	m_tx.clear();
	m_blocked.clear();
	m_enum_cursor = 0;
	m_cmd_counts.clear();
	m_logged.clear();
	m_versions.clear();
	m_spi_transfers = 0;
	m_cmd27 = 0;
	m_backbox_percent = 100;
	std::memset(m_keys, 0, sizeof(m_keys));
	std::memset(m_node_frames, 0, sizeof(m_node_frames));
	for (auto &row : m_inputs) std::memset(row, 0xff, sizeof(row)); // every switch open
	m_drm.start(cfg.display_width, cfg.display_height, 60, cfg.secondary_width, cfg.secondary_height);
	m_video_frames.clear();
	spike3_gl::display_config display = cfg.display;
	if (display.lcd_storage.empty()) {
		display.lcd_width = cfg.display_width;
		display.lcd_height = cfg.display_height;
	}
	display.video_frames = &m_video_frames;
	m_gl.start(display, cfg.log);
	m_audio.start(cfg.log);
	m_small.start(cfg.log);
	m_video_libs.start(cfg.log, cfg.read_guest_file, &m_video_frames);
	m_outputs.start(cfg.log);
	m_outputs.set_game_held(cfg.game_held);
	m_outputs.on_switch = [this](uint8_t slot, uint8_t bit, bool closed) {
		set_switch(slot, bit, closed, m_outputs.now_ns());
	};

	// the netbridge's image: its CRC and version, as the bridge reports them
	std::vector<uint8_t> elf, text;
	m_netbridge_crc = 0;
	std::memset(m_netbridge_version, 0, sizeof(m_netbridge_version));
	std::memset(m_powerdist_version, 0, sizeof(m_powerdist_version));
	m_powerdist_known = false;
	if (m_cfg.read_file && m_cfg.read_file("spike3/netbridge/netbridge.elf", elf)) m_netbridge_crc = netbridge_crc(elf);
	if (m_cfg.read_file && m_cfg.read_file("spike3/netbridge/version.txt", text)) read_version(text, m_netbridge_version);
	// the power distribution board's firmware: its version, and whether the image is one the bridge
	// reports a programmed checksum for (0.95.0's, by its SHA-256)
	if (m_cfg.read_file && m_cfg.read_file("spike3/powerdist/version.txt", text)) read_version(text, m_powerdist_version);
	if (m_cfg.read_file && m_cfg.read_file("spike3/powerdist/powerdist_ext.hex", text)) {
		uint8_t digest[32];
		spike2_crypto::sha256(text.data(), text.size(), digest);
		static const char *const KNOWN = "f8eb96998a32ff86008663f7f07f2df76c32a9c86200f690c215dc36917391a9";
		char got[65];
		for (int i = 0; i < 32; i++) std::snprintf(got + 2 * i, 3, "%02x", digest[i]);
		m_powerdist_known = std::strcmp(got, KNOWN) == 0 && m_powerdist_version[0] == 0 && m_powerdist_version[1] == 95;
	}
	char crc[16];
	std::snprintf(crc, sizeof(crc), "0x%08x", m_netbridge_crc);
	log("bridge: netbridge " + std::to_string(m_netbridge_version[0]) + "." + std::to_string(m_netbridge_version[1]) + "." +
		std::to_string(m_netbridge_version[2]) + " crc " + crc + ", power board " + std::to_string(m_powerdist_version[0]) + "." +
		std::to_string(m_powerdist_version[1]) + "." + std::to_string(m_powerdist_version[2]) + (m_powerdist_known ? " (a known image)" : ""));

	// I2C: the EEPROMs, 32 KiB each, blank as on a new board
	m_eeproms.clear();
	for (uint16_t slave : { uint16_t(0x50), uint16_t(0x57) }) {
		eeprom e;
		e.slave = slave;
		e.data.assign(32 * 1024, 0xff);
		m_eeproms.push_back(std::move(e));
	}
	m_registers.clear();
	m_register_pointer.clear();
	m_i2c_slave = 0;
}

void spike3_machine::configure(spike3_linux::config &cfg)
{
	cfg.devices = this;
	// Mesa's libgbm, libEGL and libGLESv2 need a GPU the machine has not, and ALSA's card a sound device:
	// the host's stand for them; so are the small libraries (see spike3_hle_libs.h)
	cfg.stand_ins = m_gl.libraries();
	for (auto &lib : m_audio.libraries()) cfg.stand_ins.push_back(lib);
	for (auto &lib : m_small.libraries()) cfg.stand_ins.push_back(lib);
	for (auto &lib : m_video_libs.libraries()) cfg.stand_ins.push_back(lib);
	// what the game reads of the board's identity (a NUL-terminated string)
	static const char serial[] = "10000000c0ffee00";
	cfg.files.push_back({ SERIAL_PATH, reinterpret_cast<const uint8_t *>(serial), sizeof(serial), nullptr });
}

bool spike3_machine::first_time(const std::string &what)
{
	return m_logged.insert(uint32_t(std::hash<std::string>()(what))).second;
}

// ---------------------------------------------------------------- /dev

bool spike3_machine::claims(const std::string &path) const
{
	return path == "/dev/ttyAMA5" || path == "/dev/spidev4.0" || path == "/dev/i2c-10" || path == "/dev/dri/card1";
}

// the machine has one DRM card the game drives (card1); the others it probes are not there
bool spike3_machine::absent(const std::string &path) const
{
	return path == "/dev/dri/card0" || path == "/dev/dri/renderD128" || path.rfind("/dev/input/", 0) == 0;
}

void spike3_machine::opened(const std::string &path)
{
	if (path == "/dev/ttyAMA5") { m_rx.clear(); m_tx.clear(); announce(); }
	if (path == "/dev/i2c-10") m_i2c_slave = 0;
}

bool spike3_machine::readable(const std::string &path, uint64_t now_ns) const
{
	if (path == "/dev/dri/card1") return m_drm.readable(now_ns); // a page flip's completion is due
	return path == "/dev/ttyAMA5" && !m_tx.empty();
}

uint64_t spike3_machine::next_readable_ns(const std::string &path, uint64_t now_ns) const
{
	return path == "/dev/dri/card1" ? m_drm.next_readable_ns(now_ns) : 0;
}

int64_t spike3_machine::read(const std::string &path, uint8_t *dst, uint64_t len, uint64_t now_ns)
{
	if (path == "/dev/dri/card1") return m_drm.read(dst, len, now_ns); // 0: no event is due yet, and a blocking read waits
	if (path == "/dev/ttyAMA5") {
		if (m_tx.empty()) return EMPTY; // a quiet port with VMIN/VTIME 0: nothing, and the read is over
		const size_t n = std::min<size_t>(size_t(len), m_tx.size());
		for (size_t i = 0; i < n; i++) { dst[i] = m_tx.front(); m_tx.pop_front(); }
		return int64_t(n);
	}
	if (path == "/dev/i2c-10") return i2c_read(m_i2c_slave, dst, uint32_t(len));
	return -E_NODEV;
}

int64_t spike3_machine::write(const std::string &path, const uint8_t *src, uint64_t len, uint64_t now_ns)
{
	if (path == "/dev/ttyAMA5") { bridge_write(src, len, now_ns); return int64_t(len); }
	if (path == "/dev/i2c-10") return i2c_write(m_i2c_slave, src, uint32_t(len));
	return -E_NODEV;
}

int64_t spike3_machine::ioctl(const std::string &path, uint32_t req, uint64_t arg, uint64_t now_ns, std::string &note)
{
	if (path == "/dev/dri/card1") return m_drm.ioctl(req, arg, now_ns, note);
	if (path == "/dev/spidev4.0") return spi_ioctl(req, arg, note);
	if (path == "/dev/i2c-10") return i2c_ioctl(req, arg, now_ns, note);
	return -E_NOTTY;
}

uint64_t spike3_machine::memory(const std::string &path, uint64_t offset, uint64_t len)
{
	return path == "/dev/dri/card1" ? m_drm.memory(offset, len) : 0;
}

void spike3_machine::set_switch(uint8_t slot, uint8_t input, bool closed, uint64_t now_ns)
{
	if (slot == 0) {
		// the CPU board's own inputs, the SPI channel 0 (spike3_cpuboard.cpp)
		if (input < 64) { if (closed) m_spi_idle[input / 8] &= uint8_t(~(1u << (input % 8))); else m_spi_idle[input / 8] |= uint8_t(1u << (input % 8)); }
		return;
	}
	if (slot >= 32 || input >= 64) return;
	const bool was_closed = (m_inputs[slot][input / 8] & uint8_t(1u << (input % 8))) == 0;
	if (closed) m_inputs[slot][input / 8] &= uint8_t(~(1u << (input % 8)));
	else m_inputs[slot][input / 8] |= uint8_t(1u << (input % 8));
	// the node's own local rules run off its switches: a coil whose rule names this switch (and
	// polarity) as its primary contact fires when the switch makes that edge
	if (closed != was_closed) m_outputs.switch_changed(m_inventory, slot, input, closed, now_ns);
}

spike3_inventory spike3_machine::find_devices(uint64_t image_end)
{
	return spike3_find_inventory(m_mem, spike3_memory::PROGRAM_BASE, image_end, m_cfg.folder, m_cfg.version);
}

void spike3_machine::load_inventory(uint64_t image_end)
{
	m_inventory = spike3_find_inventory(m_mem, spike3_memory::PROGRAM_BASE, image_end, m_cfg.folder, m_cfg.version);
}

bool spike3_machine::set_switch_number(uint16_t manual_id, bool closed)
{
	const spike3_device_row *d = m_inventory.find_switch(manual_id);
	if (!d || d->node < 0 || d->node > 15) return false;
	set_switch(uint8_t(d->node), uint8_t(d->bit), closed);
	return true;
}

// What rests closed, as Kiki's spike3_input.c does (spike3_switch_closed_at_rest): every flipper
// end-of-stroke ("EOS"); a "Captive" opto (not a captive *target*); the trough's numbered ball positions
// ("Trough" with a digit, not "Trough Jam")
int spike3_machine::apply_rest_states()
{
	auto lower = [](std::string s) {
		for (char &c : s) c = char(std::tolower(uint8_t(c)));
		return s;
	};
	int n = 0;
	std::string names;
	std::set<std::pair<int, int>> closed;
	auto close = [&](const spike3_device_row &d) {
		if (d.node < 0 || d.node > 15) return;
		if (!closed.insert({ d.node, d.bit }).second) return;
		set_switch(uint8_t(d.node), uint8_t(d.bit), true);
		names += (names.empty() ? "" : ", ") + d.name;
		n++;
	};
	for (const spike3_device_row &d : m_inventory.switches) {
		const std::string name = lower(d.name);
		const bool eos = name.find("eos") != std::string::npos;
		const bool captive = name.find("captive") != std::string::npos && name.find("target") == std::string::npos;
		bool trough = false;
		if (name.find("trough") != std::string::npos && name.find("jam") == std::string::npos)
			for (char c : name) if (c >= '0' && c <= '9') trough = true;
		if (!eos && !captive && !trough) continue;
		close(d);
	}
	// Kiki's profile rest_closed_switch_ids (spike3_profiles.h): e.g. Pokemon's "Meowth Up" manual 60
	for (uint16_t manual_id : m_cfg.rest_closed) {
		if (const spike3_device_row *d = m_inventory.find_switch(manual_id)) close(*d);
	}
	if (n) log("devices: " + std::to_string(n) + " switches rest closed: " + names);
	return n;
}

int spike3_machine::apply_profile_rest_states()
{
	int n = 0;
	std::string names;
	for (uint16_t manual_id : m_cfg.rest_closed) {
		const spike3_device_row *d = m_inventory.find_switch(manual_id);
		if (!d || d->node < 0 || d->node > 15) continue;
		set_switch(uint8_t(d->node), uint8_t(d->bit), true);
		names += (names.empty() ? "" : ", ") + d->name;
		n++;
	}
	if (n) log("devices: " + std::to_string(n) + " profile switches rest closed: " + names);
	return n;
}

std::vector<uint8_t> spike3_machine::eeprom_nvram() const
{
	std::vector<uint8_t> out;
	for (const auto &e : m_eeproms) {
		const uint32_t size = uint32_t(e.data.size());
		out.push_back(uint8_t(e.slave));
		out.push_back(uint8_t(e.slave >> 8));
		for (int i = 0; i < 4; i++) out.push_back(uint8_t(size >> (8 * i)));
		out.insert(out.end(), e.data.begin(), e.data.end());
	}
	return out;
}

void spike3_machine::set_eeprom_nvram(const uint8_t *data, size_t size)
{
	for (size_t p = 0; size - p >= 6; ) {
		const uint16_t slave = uint16_t(data[p] | (data[p + 1] << 8));
		const size_t n = data[p + 2] | (data[p + 3] << 8) | (data[p + 4] << 16) | (size_t(data[p + 5]) << 24);
		p += 6;
		if (size - p < n) return;
		if (eeprom *e = find_eeprom(slave))
			if (n == e->data.size()) std::memcpy(e->data.data(), data + p, n);
		p += n;
	}
}

std::string spike3_machine::summary() const
{
	std::string s = m_outputs.summary() + "\nnetbridge commands:";
	for (const auto &c : m_cmd_counts) {
		char b[40];
		std::snprintf(b, sizeof(b), " %02x/%02x x%llu", unsigned(c.first >> 8), unsigned(c.first & 0xff), (unsigned long long)c.second);
		s += b;
	}
	return s;
}
