// license:BSD-3-Clause

// PinMAME Spike 3 subsystem - the CPU board's devices, as the game reaches them through /dev
//
// Spike 3's CPU board (a Raspberry Pi CM4 class module) differs from Spike 2's i.MX6 in how the game
// reaches the machine:
//
//   /dev/ttyAMA5     the netbridge: an RP2040 on the CPU board that frames every request as
//                    STX cmd id payload checksum ETX (0x1b escapes 02, 03 and 1b with bit 7 set).
//                    The game's own commands (power distribution, the backbox's brightness, the LCD
//                    backlight, the LED strips) are answered or taken here; everything for a node
//                    board is command 0x41, whose inner command goes through a per-slot XOR cipher
//   /dev/spidev4.0   the cabinet's own inputs (channel 0), polled as eight bytes
//   /dev/i2c-10      the EEPROMs (0x57 holds the settings), the amplifier (TAS5711 at 0x1b)
//   /dev/dri/card1   the LCD, by KMS (spike3_drm)
//
// The node boards are the same family as Spike 2's (the same firmware images, the same chips): what
// the netbridge says of them is the board's own reply to GetVersion (0xfe), the key fetches (0xfc,
// 0xfd, 0xf9), the switch poll (0x11) and the rest. Each board reports the version of the firmware
// image the game holds for its kind and chip - read here from the title's own .hex files.
//
// Bring-up stage: what the game's traffic shows it needs is modelled; the rest is logged once.

#pragma once

#include "spike3_drm.h"
#include "spike3_hle_audio.h"
#include "spike3_hle_av.h"
#include "spike3_hle_gl.h"
#include "spike3_hle_libs.h"
#include "spike3_hle_video.h"
#include "spike3_inventory.h"
#include "spike3_linux.h"
#include "spike3_outputs.h"

#include <array>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <vector>

class spike3_machine : public spike3_devices
{
public:
	// A node board a title has: its bus address, the chip it runs, and the firmware family its image
	// is named for ("pinnode", "coil4node", "ws2812node")
	struct board { uint8_t slot = 0; uint32_t chip = 0; std::string firmware; std::string chip_token; bool optional = false; bool qr = false; };

	struct config
	{
		std::function<void (const std::string &)> log;
		// The title's folder (/games/<game>): its node firmware, the netbridge and the power board's
		// images, by name relative to it, whole
		std::function<bool (const std::string &, std::vector<uint8_t> &)> read_file;
		// Any file of the machine by the path the game gives (a clip: "./assets/lcd/.../*.asset")
		std::function<bool (const std::string &, std::vector<uint8_t> &)> read_guest_file;
		std::function<std::vector<std::string> ()> list_game_files;
		std::vector<board> boards;
		// Profile facts (spike3_profiles.h): manual switches closed at rest besides the name rule,
		// and drivers whose long CoilTrigger holds until the game's own 0x4D release
		std::vector<uint16_t> rest_closed;
		std::vector<std::pair<uint8_t, uint8_t>> game_held;
		// The title folder and version for profile-driven inventory group corrections (spike3_profiles.h)
		std::string folder, version;
		uint32_t display_width = 1920, display_height = 1080;
		// A declared second display (spike3_profiles.h: Fallout's 800x480 Playfield LCD); 0 = single screen
		uint32_t secondary_width = 0, secondary_height = 0;
		// true: the secondary display is horizontally mirrored (Spike 2 spike2_lcd_topper)
		bool secondary_mirrored = false;
		spike3_gl::display_config display;   // the LCD: ANGLE's directory and where the frames go
	};

	explicit spike3_machine(spike3_memory &mem) : m_mem(mem), m_drm(mem), m_gl(m_drm) {}

	void start(const config &cfg);
	// The libraries the host stands in for, and what the program needs beside its files
	void configure(spike3_linux::config &cfg);

	// spike3_devices
	bool claims(const std::string &path) const override;
	bool absent(const std::string &path) const override;
	void opened(const std::string &path) override;
	int64_t read(const std::string &path, uint8_t *dst, uint64_t len, uint64_t now_ns) override;
	int64_t write(const std::string &path, const uint8_t *src, uint64_t len, uint64_t now_ns) override;
	int64_t ioctl(const std::string &path, uint32_t req, uint64_t arg, uint64_t now_ns, std::string &note) override;
	uint64_t ioctl_ns(const std::string &path, uint32_t req, uint64_t now_ns) override;
	bool readable(const std::string &path, uint64_t now_ns) const override;
	uint64_t next_readable_ns(const std::string &path, uint64_t now_ns) const override;
	uint64_t memory(const std::string &path, uint64_t offset, uint64_t len) override;

	spike3_drm &display() { return m_drm; }
	spike3_gl &graphics() { return m_gl; }
	spike3_audio &audio() { return m_audio; }

	// A switch of a board, by its node slot and the input's number in the board's poll (input p: byte p/8, bit p%8,
	// 1 = open, so closed is the bit clear): the 0x11 switch poll and, for the CPU board's own inputs (slot 0, the
	// SPI channel 0), the cabinet's buttons
	void set_switch(uint8_t slot, uint8_t input, bool closed, uint64_t now_ns = 0);
	std::string summary() const;
	// The game's own device tables (switches, drivers, lamps), found by structure in its image, which
	// ends at `image_end` (spike3_linux::program_end()): their manual callouts, boards and pins
	spike3_inventory find_devices(uint64_t image_end);
	// Finds the tables once and keeps them (find_devices' tables are static initialized data of the
	// program image, there from its load)
	void load_inventory(uint64_t image_end);
	const spike3_inventory &inventory() const { return m_inventory; }
	// A switch by its manual callout (e.g. Start Button 93, Left Coin 96 on AC/DC) and whether it is open
	bool set_switch_number(uint16_t manual_id, bool closed);
	// Closes the switches that rest closed on the machine: the trough's ball positions (not "Trough
	// Jam") and the flippers' end-of-stroke switches ("... EOS"); returns how many
	int apply_rest_states();
	// Closes only the profile's rest_closed_switch_ids (spike3_profiles.h), e.g. Pokemon's "Meowth Up";
	// called when PinMAME first finds the inventory so the emulator's own rest state matches Kiki's
	int apply_profile_rest_states();
	spike3_outputs &outputs() { return m_outputs; }

	// What the board keeps across power cycles, its I2C EEPROMs (0x50 and 0x57), for the NVRAM block:
	// [slave, u16][size, u32][bytes] each, little endian, as Spike 2's boards store theirs
	std::vector<uint8_t> eeprom_nvram() const;
	void set_eeprom_nvram(const uint8_t *data, size_t size);

	// The netbridge image's CRC-32 as the bridge reports it: its .text, .rodata and .binary_info
	// sections chained (0 when the image is not an ELF with them)
	static uint32_t netbridge_crc(const std::vector<uint8_t> &elf);

private:
	spike3_memory &m_mem;
	spike3_drm m_drm;
	spike3_gl m_gl;
	spike3_audio m_audio;
	spike3_small_libs m_small;
	spike3_video_frames m_video_frames;
	spike3_video_libs m_video_libs;
	spike3_inventory m_inventory;
	spike3_outputs m_outputs;
	config m_cfg;

	// ---- the netbridge
	std::vector<uint8_t> m_rx;             // bytes the game wrote, not yet a whole frame
	std::deque<uint8_t> m_tx;              // bytes the game has yet to read
	uint32_t m_netbridge_crc = 0;
	uint8_t m_netbridge_version[3] = {}, m_powerdist_version[3] = {};
	bool m_powerdist_known = false;
	uint8_t m_backbox_percent = 100;
	uint32_t m_cmd27 = 0;
	std::set<uint8_t> m_blocked;           // slots the game has taken off enumeration (0xf0 0x20)
	size_t m_enum_cursor = 0;
	std::map<uint32_t, uint64_t> m_cmd_counts;   // (cmd << 8 | inner) -> frames
	std::set<uint32_t> m_logged;
	bool first_time(const std::string &what);
	void log(const std::string &line) const { if (m_cfg.log) m_cfg.log(line); }

	void bridge_write(const uint8_t *src, uint64_t len, uint64_t now_ns);
	void announce();
	static uint8_t checksum(const uint8_t *p, size_t n);
	void frame(const std::vector<uint8_t> &logical, uint64_t now_ns);
	void reply(uint8_t cmd, uint8_t id, const std::vector<uint8_t> &payload);
	void node_frame(const std::vector<uint8_t> &logical, uint64_t now_ns);
	void node_reply(uint8_t id, std::vector<uint8_t> inner);   // the inner bytes, checked, in a 0x41 frame
	void node_timeout(uint8_t id, uint8_t hint);
	const board *board_at(uint8_t slot) const;
	bool version_of(const board &b, uint8_t v[4]);
	static void cipher(const uint8_t key[16], uint8_t slot, uint8_t len, uint8_t *buf);
	uint8_t m_keys[32][16] = {};
	uint32_t m_node_frames[32] = {};       // frames addressed to each board since its last GetStatus
	uint8_t m_inputs[32][8] = {};          // each board's input image: 8 bytes, 1 = open (the board's 0x11 reply)
	std::map<uint8_t, std::array<uint8_t, 4>> m_versions;

	// ---- the CPU board's own inputs, over SPI: channel 0 (the cabinet's service buttons and coin door)
	uint8_t m_spi_idle[8] = { 0x00, 0xff, 0x7f, 0xff, 0xff, 0xff, 0xff, 0xff };
	uint64_t m_spi_transfers = 0;
	uint32_t m_spi_hz = 0;         // the clock the game set on the CPU board's SPI port (0: none yet: 1 MHz)
	uint64_t m_spi_wait_ns = 0;    // the last transfer's wire time, which its ioctl waits
	int64_t spi_ioctl(uint32_t req, uint64_t arg, std::string &note);

	// ---- the EEPROMs and the amplifier, over I2C
	struct eeprom { uint16_t slave = 0; std::vector<uint8_t> data; uint32_t pointer = 0; };
	std::vector<eeprom> m_eeproms;
	std::map<uint16_t, std::map<uint8_t, uint8_t>> m_registers;   // a chip's 8-bit registers
	std::map<uint16_t, uint8_t> m_register_pointer;
	uint16_t m_i2c_slave = 0;
	int64_t i2c_ioctl(uint32_t req, uint64_t arg, uint64_t now_ns, std::string &note);
	int64_t i2c_write(uint16_t slave, const uint8_t *p, uint32_t n);
	int64_t i2c_read(uint16_t slave, uint8_t *p, uint32_t n);
	eeprom *find_eeprom(uint16_t slave);
};
