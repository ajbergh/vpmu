// license:BSD-3-Clause

// PinMAME Spike 3 subsystem - the node boards' output commands, decoded to the game's own devices
//
// The inner 0x41 frames the game sends to a board (spike3_nodes.cpp) carry its outputs: the coil
// commands and the lamp writes. Kiki's protocol document ("Cmd 0x41", "Confirmed 0x40 long-form
// wrapper behavior", "Confirmed 0x41 long-form CoilConfig") gives the layouts:
//
//   0x40  CoilTrigger, long form (11 bytes with the checksum): [cmd][driver][kick level]
//         [kick ms LE16][hold level][hold ms LE16][two trailing bytes][checksum] (the 0x31 config is the
//         same in wire-format notes); short form: [cmd][driver][checksum]; 0x4D releases the driver.
//         On a servo node (Pokemon LE's SPI servo board, a topper servo board) the long form's inner[2]
//         is the raw position target (0xff releases): Kiki nodebus_output.c decode_servo_driver.
//   0x41  CoilConfig/rule: [cmd][driver][checksum] clears the driver's rule; longer: its configuration
//   0x45  CoilShiftData: [cmd][driver][count u16][repeat][checksum]. On servo nodes the final byte is
//         the duty/position (Kiki decode_servo_driver); on coil nodes Kiki's compatibility projection
//         uses it as level for count (clamped 1..1000) or 120 ms.
//   0x46  CoilSetMask: [cmd][mask u16 LE][checksum] - an inhibit configuration, never an energised
//         bitmap; a set bit gates that board driver's output off.
//   0x50  Three bytes: [first LP index][second LP index][enable] - one motor's two alternating phase
//         lines (Kiki "Spike 2 paired AC motors": enabled publishes both at 255, zero stops both).
//         Six bytes: a magnet sensor board's mode block.
//   0x80-0xBF  SetLEDMultiple2 and 0xC0-0xCF the pin node's contiguous lamp writes: decoded by the
//              grammar of Kiki's nodebus_lamp_command.c (the LPC1313 96-channel parser, 1.43's
//              strict embedded mode): the selected channels are the board's LP numbers, which the
//              inventory names
//   0x31-0x34, 0x51-0x58, 0x5b  tmc5041node/pinnode steppers and motor channels: the same layouts as
//              spike2_devices.cpp (0x32 set-up, 0x31 relative move, 0x34 home, 0x33 stop; motor
//              channels 0x51/0x57 set-up, 0x53/0x54/0x55/0x58/0x5b run, 0x56 stop)
//
// The driver index is the board's DR number, which is the inventory's driver row for that board and
// position: what it names (Trough, Auto Plunger, Left Flipper, ...) is the manual's number. A driver
// named MOTOR, SERVO, STEPPER or MAGNET is a mechanism; the mechanism list follows Spike 2's
// mech_find/motor_at: machine boards (node < 12) first, by node with motors before steppers, then
// toys, then magnets; topper boards (node >= 12) after all of them so no table number shifts.

#pragma once

#include "spike3_inventory.h"

#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <utility>
#include <vector>

class spike3_outputs
{
public:
	// Direct CoilTrigger pulses only, excluding zero-level writes and local reflexes.
	std::function<void (const std::string &)> on_pulse;
	// Switch changes made by the library-moved mechanisms (toys and steppers)
	std::function<void (uint8_t slot, uint8_t bit, bool closed)> on_switch;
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
	// Table-visible mechanism n, as spike2_mech/motor_at: a board motor/servo's drive or setpoint,
	// a toy's place (0-1000 linear, 0-359 looping), a stepper's steps/count, or a magnet's state.
	// Machine boards (node < 12) come first; topper boards (node >= 12) are appended after them.
	int mech(int mech_no) const;
	int mech_count() const;
	// Stepper status reply body (position, progress, flags) for nodes 0x38..0x3d; false when unknown.
	// Clears a refused move flag like Spike 2. Uses the request timestamp, not a cached one.
	bool stepper_status(uint8_t slot, uint8_t channel, uint64_t now_ns, int &position, uint16_t &progress, uint8_t &flags);
	uint64_t now_ns() const { return m_now_ns; }

private:
	enum mech_kind { MECH_MOTOR = 0, MECH_SERVO = 1, MECH_STEPPER = 2, MECH_TOY = 3, MECH_MAGNET = 4 };
	enum toy_drive_kind { TOY_CHANNEL = 0, TOY_COIL = 1, TOY_LINES = 2 };
	struct coil
	{
		uint16_t manual_id = 0;
		int node = -1, bit = 0, slot = -1;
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
		bool servo = false;
		int servo_target = 0;
		bool servo_active = false;
		bool pattern_active = false;
		int pattern_count = 0, pattern_repeat = 0;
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
	struct stepper
	{
		uint32_t key = 0;
		int slot = -1, channel = 0, manual_id = 0;
		std::string name;
		bool set_up = false, pinnode = false, turning = false, replace = false;
		bool homing = false, stopped = false, refused = false;
		uint16_t home_distance = 0;
		uint32_t home_speed = 200;
		int8_t limit[2] = { -1, -1 };
		int32_t length = 0, from = 0, to = 0;
		uint64_t start_ns = 0, end_ns = 0, settled_ns = 0;
	};
	struct motor
	{
		uint32_t key = 0;
		int slot = -1, channel = 0, channel_b = -1, manual_id = 0;
		std::string name;
		bool pair = false, magnet = false;
		int level = 0, drive = 0, position = 0, power = 0;
		int magnet_mode = 0;
		int toy = -1;
		int8_t input_a = -1, input_b = -1, watch = -1;
		uint8_t raw_a = 0, raw_b = 0, raw_watch = 0, raw_until = 0;
		uint8_t flags = 0;
		uint8_t accel = 0, decel = 0;
		uint16_t settle1 = 0, settle2 = 0;
		uint64_t run_start_ns = 0, run_end_ns = UINT64_MAX, settle1_end_ns = 0, settle_end_ns = 0;
		bool settling = false;
	};
	struct toy
	{
		std::string name;
		uint8_t node = 0;
		uint32_t key = UINT32_MAX;
		int drive = TOY_CHANNEL;
		uint8_t out_node = 0;
		int16_t out[3] = { -1, -1, -1 };
		bool loop = false, open_at_place = false;
		uint64_t travel_ns = 1000000000ull;
		uint8_t ref_power = 0;
		double half = 0.03, x = 0.0;
		std::vector<std::pair<uint8_t, double>> places; // input, place 0-1
		uint8_t repeat = 0;
		int8_t lock = -1;
		uint64_t lock_ns = 0;
		mutable uint64_t at_ns = 0, rest_ns = 0;
	};
	struct mech_seed
	{
		int kind = MECH_MOTOR;
		uint32_t key = 0;
		uint8_t slot = 0;
		uint16_t channel = 0;
		int manual_id = 0;
		std::string name;
		bool topper = false;
		int rank = 0;
	};
	struct mech_entry
	{
		int kind = MECH_MOTOR;
		uint8_t slot = 0;
		uint16_t channel = 0;
		uint32_t key = 0;
		int toy_index = -1;
		bool topper = false;
		int rank = 0;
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
	mutable uint64_t m_now_ns = 0;
	std::set<uint8_t> m_servo_slots;
	std::map<uint8_t, uint16_t> m_masks; // 0x46 CoilSetMask per slot
	std::map<uint8_t, uint32_t> m_timers; // 0x42 pin-node timer prescaler per slot
	std::map<uint8_t, std::pair<int, uint64_t>> m_strobes; // 0x42 servo strobe: level, end_ns
	std::map<uint32_t, stepper> m_steppers; // (slot << 8) | channel
	std::map<uint32_t, motor> m_motors;     // (slot << 8) | channel
	std::set<uint32_t> m_motor_lines;       // slot * WIDE_CHANNELS + channel driven by 0x50
	std::vector<mech_seed> m_mech_seeds;
	mutable std::vector<toy> m_toys;
	mutable std::map<uint32_t, bool> m_switch_state; // (slot << 8) | bit, current level
	mutable std::set<uint32_t> m_switched;          // switches the library already reported
	coil &coil_for(const spike3_inventory &inv, uint8_t slot, uint8_t index, uint64_t now_ns);
	lamp &lamp_for(const spike3_inventory &inv, uint8_t slot, uint16_t channel, uint64_t now_ns);
	bool apply_leds(const spike3_inventory &inv, uint8_t slot, uint8_t cmd, const uint8_t *payload, size_t length, uint64_t now_ns, unsigned channels);
	int coil_level_at(const coil &c, uint64_t now_ns) const;
	int led_level_at(uint8_t slot, uint16_t channel, uint64_t now_ns) const;
	int motor_drive_at(const motor &m, uint64_t now_ns) const;
	bool motor_input_active(uint8_t slot, uint8_t raw) const;
	bool switch_closed(uint8_t slot, uint8_t bit) const;
	void set_synth_switch(uint8_t slot, uint8_t bit, bool closed, uint64_t now_ns) const;
	void build_mech_seeds(const spike3_inventory &inv);
	void build_toys(const spike3_inventory &inv);
	void toy_attach(uint32_t key, motor &m, uint64_t now_ns, int8_t target = -1);
	int toy_drive_at(const toy &t, uint64_t now_ns) const;
	void toy_switches(const toy &t, uint64_t now_ns) const;
	void toys_tick(uint64_t now_ns) const;
	int stepper_position(const stepper &s, uint64_t now_ns) const;
	bool stepper_at_limit(const stepper &s, int side, int32_t position) const;
	void stepper_move(stepper &s, int32_t to, uint64_t duration_ns, uint64_t now_ns);
	void stepper_home(stepper &s, uint8_t dir, uint64_t now_ns);
	void run_stepper_switches(uint64_t now_ns) const;
	std::vector<mech_entry> mech_list() const;
	int mech_value(const mech_entry &e) const;
	void publish_mech_snapshot() const;
	mutable std::mutex m_snapshot_mutex;
	mutable std::vector<int> m_mech_snapshot;
};
