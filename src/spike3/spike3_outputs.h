// license:BSD-3-Clause

// PinMAME Spike 3 subsystem - the node boards' output commands, decoded to the game's own devices
//
// The inner 0x41 frames the game sends to a board (spike3_nodes.cpp) carry its outputs: the coil
// commands and the lamp writes. Kiki's protocol document ("Cmd 0x41", "Confirmed 0x40 long-form
// wrapper behavior", "Confirmed 0x41 long-form CoilConfig") gives the layouts:
//
//   0x40  CoilTrigger, long form (11 bytes with the checksum): [cmd][driver][kick level]
//         [kick ms LE16][hold level][hold ms LE16][two trailing bytes][checksum] (the 0x31 config is the
//         same in wire-format notes); short form: [cmd][driver][checksum]; 0x4D releases the driver
//   0x41  CoilConfig/rule: [cmd][driver][checksum] clears the driver's rule; longer: its configuration
//   0x80-0xBF  SetLEDMultiple2 and 0xC0-0xCF the pin node's contiguous lamp writes: decoded by the
//              grammar of Kiki's nodebus_lamp_command.c (the LPC1313 96-channel parser, 1.43's
//              strict embedded mode): the selected channels are the board's LP numbers, which the
//              inventory names
//
// The driver index is the board's DR number, which is the inventory's driver row for that board and
// position: what it names (Trough, Auto Plunger, Left Flipper, ...) is the manual's number.

#pragma once

#include "spike3_inventory.h"

#include <cstdint>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

class spike3_outputs
{
public:
	// Direct CoilTrigger pulses only, excluding zero-level writes and local reflexes.
	std::function<void (const std::string &)> on_pulse;
	void start(std::function<void (const std::string &)> log);
	// Drivers whose long CoilTrigger is game-held (Kiki game_held_driver_addresses): it stays at
	// its fire level until the game's own 0x4D CoilStop, with no auto-expiry
	void set_game_held(const std::vector<std::pair<uint8_t, uint8_t>> &drivers);
	// One inner frame addressed to a board: inner[0] the command, inner[len-1] its checksum
	void frame(const spike3_inventory &inv, uint8_t slot, const uint8_t *inner, size_t len, uint64_t now_ns);
	// A WS2812 strip's lamp frame (netbridge command 0x2f): the same node grammar, with up to 512
	// channels rather than a pin node's 96. The slot is the strip board's node address.
	void wide_frame(const spike3_inventory &inv, uint8_t slot, const uint8_t *inner, size_t len, uint64_t now_ns);
	// A switch of a board changed: a coil with a local rule whose primary contact is that switch (and
	// polarity) fires its pulse on the board, the way the node firmware's reflex does
	void switch_changed(const spike3_inventory &inv, uint8_t slot, uint8_t bit, bool closed, uint64_t now_ns);
	// "coils: Trough (8-DR-1) fired 5; rules armed: Left Flipper (8-DR-5); ..." (empty before any)
	std::string summary() const;
	// Manual driver numbers 1..32, then custom outputs 51 and up. Lower
	// flippers are also mirrored to 48/46 and their rule enable to 33.
	// Pokemon LE board 10 uses DR6/7 as position controls, numbered 5/6
	// separately from the slings. Publish those on custom outputs 65/66.
	bool pokemon_servos = false;
	void sample(uint64_t now_ns, uint8_t *sol, size_t nsol, uint8_t *lamps, size_t nlamps) const;
	// Drain the lamps whose sampled level changed on the last sample() call (manual lamp number, level)
	unsigned take_dirty_lamps(uint16_t *ids, uint8_t *values, unsigned capacity);

private:
	struct coil
	{
		uint16_t manual_id = 0;
		int node = -1, bit = 0;
		std::string name;
		int fires = 0, stops = 0, rules = 0, cleared = 0, level = 0, duration = 0;
		uint64_t until_ns = 0, hold_until_ns = 0;
		int hold_drive = 0;
		int drive = 0;
		bool held = false;
		bool game_held = false, latched = false; // game_held: long CoilTrigger holds until 0x4D
		int latch_level = 0;
		int reflex_fires = 0, reflex_releases = 0; // the node's local rule's own fires (primary contact, EOS)
		// the last CoilConfig's fields (Kiki's nodebus_output.c configure_reflex_driver: the 47/48-byte
		// form): the local reflex switch, its polarity, the pulse level and length (ticks of a 1 kHz
		// node), the hold level and the end-of-stroke reference
		int rule_primary = -1, rule_secondary = -1, rule_pulse_level = 0, rule_pulse_ticks = 0, rule_hold_level = 0;
		bool rule_primary_closed = false;
		uint64_t last_ns = 0;
	};
	struct lamp
	{
		uint16_t manual_id = 0;
		int node = -1, bit = 0;
		std::string name;
		int level = 0, time = 0, updates = 0, initial = 0;
		mutable int published = 0;
		int at(uint64_t now) const
		{
			// Same 16 ms LED fade units as the Spike 2 pin nodes.
			const uint64_t span = uint64_t(time) * 16000000;
			const uint64_t elapsed = now >= last_ns ? now - last_ns : 0;
			if (time <= 1 || elapsed >= span) return level;
			return initial + int(int64_t(level - initial) * int64_t(elapsed) / int64_t(span));
		}
		uint64_t last_ns = 0;
	};
	std::map<int, coil> m_coils; // by board and driver, since manual IDs can overlap
	std::vector<int32_t> m_driver_lookup, m_lamp_lookup; // (slot << 8) | index -> inventory row
	const spike3_inventory *m_lookup_inv = nullptr;
	size_t m_lookup_drivers = 0, m_lookup_lamps = 0;
	void ensure_lookup(const spike3_inventory &inv);
	std::map<int, lamp> m_lamps; // by manual id
	std::map<uint32_t, uint64_t> m_counts; // output commands seen, by (cmd << 8 | slot)
	mutable std::vector<std::pair<uint16_t, uint8_t>> m_dirty_lamps;
	std::set<uint32_t> m_held_drivers; // (slot << 8) | driver index, from the title profile
	size_t m_bad_led = 0; // lamp commands the grammar refused
	std::set<std::string> m_noted; // what was noted once
	std::function<void (const std::string &)> m_log;
	coil &coil_for(const spike3_inventory &inv, uint8_t slot, uint8_t index, uint64_t now_ns);
	lamp &lamp_for(const spike3_inventory &inv, uint8_t slot, uint16_t channel, uint64_t now_ns);
	void apply_leds(const spike3_inventory &inv, uint8_t slot, uint8_t cmd, const uint8_t *payload, size_t length, uint64_t now_ns, unsigned channels);
};
