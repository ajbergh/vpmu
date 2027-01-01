// license:BSD-3-Clause

// PinMAME Spike 3 subsystem - the node boards' output commands decoded to the game's own devices. See
// spike3_outputs.h

#include "spike3_outputs.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace {

// The pin nodes' lamp grammar, as Kiki's nodebus_lamp_command.c implements the LPC1313 parser: 96
// channels (12 groups of 8), and the 1.43 image is the strict embedded-mode one
struct lamp_ev { uint16_t channel = 0; uint8_t level = 0, time = 0; };
constexpr unsigned PIN_CHANNELS = 96;
constexpr unsigned WIDE_CHANNELS = 512;
constexpr int32_t STEPS_PER_TURN = 200;
constexpr int32_t OPTO_STEPS = 3;
constexpr uint64_t STATUS_SETTLE_NS = 10000000;
constexpr uint32_t PINNODE_STEPS_PER_S = 200;

std::string upper(std::string s)
{
	for (char &c : s) c = char(std::toupper((unsigned char)c));
	return s;
}

bool has_token(const std::string &s, const char *token)
{
	return s.find(token) != std::string::npos;
}

std::string row_upper(const spike3_device_row &r)
{
	return !r.upper.empty() ? r.upper : upper(r.name);
}

// A driver the inventory names as a mechanism. Spike 2's device list classifies a coil named SERVO as
// a servo and one named MOTOR as a motor; Spike 3 adds stepper and magnet rows.
int driver_class(const std::string &name, int node)
{
	const std::string u = upper(name);
	if (has_token(u, "STEPPER")) return 2;
	if (has_token(u, "SERVO")) return 1;
	if (node >= 12 && (has_token(u, "HEAD UP/DOWN") || has_token(u, "HEAD LEFT/RIGHT"))) return 1;
	if (has_token(u, "MAGNET")) return 4;
	if (has_token(u, "MOTOR")) return 0;
	return -1;
}

// Spike 2's toy_rules (src/spike2/spike2_devices.cpp), kept as facts of the titles the library moves:
// the switches along each mechanism, its travel time and the output that drives it.
struct toy_rule
{
	const char *name;
	const char *places[8];
	bool loop, open_at_place;
	uint32_t travel_ms;
	double half, start;
	const char *lock;
	uint32_t lock_ms;
	uint8_t drive; // 0 channel, 1 coil, 2 LED lines
	const char *out[3];
	uint8_t ref_power = 0;
	uint8_t repeat = 0;
};
const toy_rule toy_rules[] = {
	{ "Iron Maiden's lock ramp", { "RAMP MOTOR CPU UNLOAD", "RAMP MOTOR FLAT", "RAMP MOTOR UNLOAD", "RAMP MOTOR LOAD" }, false, false, 2400, 0.04, 0.0, nullptr, 0 },
	{ "Iron Maiden's diverter", { "DIVERTER MOTOR DOWN", "DIVERTER MOTOR UP" }, false, false, 600, 0.06, 0.0, nullptr, 0 },
	{ "Batman 66's crane", { "CRANE POS. #1 (HOME)", "CRANE POS. #2", "CRANE POS. #3", "CRANE POS. #4", "CRANE POS. #5", "CRANE POS. #6 (AWAY)" },
		false, false, 1500, 0.03, 0.0, nullptr, 0 },
	{ "Batman 66's turntable", { "TURNTABLE POS. #1 HOME", "TURNTABLE POS. #2", "TURNTABLE POS. #3 AWAY" }, false, false, 2000, 0.05, 0.0,
		"TURNTABLE MOTOR LOCATION", 250 },
	{ "Elvira's crypt", { "CRYPT MOTOR SW 1", "CRYPT MOTOR SW 2", "CRYPT MOTOR SW 3" }, false, false, 2000, 0.04, 0.5, nullptr, 0 },
	{ "Elvira's house diverter", { "HOUSE DIVERTER MOTOR DOWN", "HOUSE DIVERTER MOTOR UP" }, true, false, 1200, 0.04, 0.5, nullptr, 0 },
	{ "Elvira's house ramp", { "HOUSE RAMP MOTOR DOWN", "HOUSE RAMP MOTOR UP" }, true, true, 2000, 0.04, 0.0, nullptr, 0 },
	{ "Elvira's turret", { "TURRET OPTO 4", "TURRET OPTO 3", "TURRET OPTO 2", "TURRET OPTO 1" }, true, false, 4000, 0.03, 0.0, nullptr, 0 },
	{ "JAWS' shark fin", { "SHARK POSITION 1", "SHARK POSITION 2", "SHARK POSITION 3", "SHARK POSITION 4", "SHARK POSITION 5", "SHARK POSITION 6",
		"SHARK POSITION 7" }, false, false, 7220, 0.03, 0.5, nullptr, 0, 0, {}, 20 },
	{ "Jurassic Park's T-Rex head", { "T-REX UP", "T-REX MID", "T-REX DOWN" }, false, false, 1500, 0.04, 0.0, nullptr, 0 },
	{ "Dungeons & Dragons' chest", { "TOPPER TEETH", "TOPPER CLOSED", "TOPPER GOLD" }, false, false, 400, 0.08, 0.5, nullptr, 0 },
	{ "Dungeons & Dragons' chest (1.01)", { "TOPPER MOUTH", "TOPPER GOLD" }, false, true, 400, 0.42, 0.5, nullptr, 0 },
	{ "John Wick's car", { "CAR MOTOR HOME", "CAR MOTOR AWAY" }, false, false, 1200, 0.04, 0.0, nullptr, 0 },
	{ "The Mandalorian's mini playfield", { "MINI PF UP", "MINI PF DOWN" }, false, false, 2500, 0.04, 0.0, nullptr, 0 },
	{ "JAWS' shark", { "SHARK UP-MAG SW", "SHARK DOWN-MAG SW" }, true, false, 3000, 0.03, 0.0, nullptr, 0, 1, { "SHARK MOTOR UP/DOWN" } },
	{ "Godzilla's shield", { "SHIELD MOTOR OPEN", "SHIELD MOTOR CLOSED" }, true, false, 3000, 0.03, 0.0, nullptr, 0, 1, { "SHIELD MOTOR" } },
	{ "Led Zeppelin's Electric Magic", { "ELECTRIC MAGIC MOTOR DOWN", "ELECTRIC MAGIC MOTOR UP" }, true, false, 3000, 0.03, 0.0, nullptr, 0,
		1, { "ELECTRIC MAGIC MOTOR" } },
	{ "Avengers' disc scoop", { "DISC SCOOP DOWN", "DISC SCOOP UP" }, true, false, 800, 0.08, 0.0, nullptr, 0, 1, { "MOTOR-DISC UP/DOWN" } },
	{ "X-Men's Sentinel head", { "SENTINEL HEAD DOWN", "SENTINEL HEAD UP" }, true, false, 1000, 0.04, 0.0, nullptr, 0, 1, { "SENTINEL MOTOR" } },
	{ "Jurassic Park's raptor bank", { "MOTOR 1", "MOTOR 2" }, true, false, 3000, 0.03, 0.0, nullptr, 0, 1, { "MOTOR-RAPTOR PIT" } },
	{ "Metallica's grave marker", { "GRAVE MARKER UP", "GRAVE MARKER DN" }, true, false, 3000, 0.03, 0.0, nullptr, 0, 1, { "GRAVE MARKER MOTOR" } },
	{ "Venom's 180 scoop", { "SCOOP MOTOR 1", "SCOOP MOTOR 2", "SCOOP MOTOR 3" }, true, true, 3000, 0.012, 0.0, nullptr, 0,
		1, { "180 SCOOP MOTOR" } },
	{ "Star Wars' fork ramp", { "FORK RAMP HOME", "FORK RAMP MID", "FORK RAMP UP" }, true, false, 3000, 0.03, 0.0, nullptr, 0 },
	{ "Guardians' orb", { "ORB MOTOR HOME", "ORB MOTOR AWAY" }, false, false, 800, 0.04, 1.0, nullptr, 0,
		2, { "MOTOR A ENABLE-ORB", "MOTOR A CONTROL 1A-ORB", "MOTOR A CONTROL 2A-ORB" } },
	{ "Guardians' Groot jaw", { "GROOT MOTOR HOME", "GROOT MOTOR AWAY" }, false, false, 2000, 0.04, 0.0, nullptr, 0,
		2, { "MOTOR B ENABLE-GROOT JAW", "MOTOR B CONTROL 1A-GROOT JAW", "MOTOR B CONTROL 2A-GROOT JAW" } },
	{ "Aerosmith's toy box", { "MOTOR HOME", "MOTOR AWAY" }, true, false, 3000, 0.03, 0.0, nullptr, 0,
		2, { "MOTOR A ENABLE", "MOTOR A CONTROL 2A", "MOTOR A CONTROL 1A" } },
	{ "Stranger Things' screen ramp", { "SCREEN MOTOR DOWN", "SCREEN MOTOR UP" }, false, false, 1200, 0.04, 0.0, nullptr, 0,
		2, { nullptr, "MOTOR A CONTROL 1A-SCREEN", "MOTOR A CONTROL 2A-SCREEN" } },
	{ "Deadpool's topper", { "MOTOR UP", "MOTOR MID", "MOTOR DOWN" }, true, false, 3000, 0.04, 0.0, nullptr, 0 },
	{ "Star Wars' R2-D2", { "R2-D2 AWAY OPTO", "R2-D2 MID OPTO", "R2-D2 HOME OPTO" }, false, false, 2000, 0.05, 1.0, nullptr, 0 },
	{ "X-Men's topper", { "TOPPER - OPTO 1", "TOPPER - OPTO 2", "TOPPER - OPTO 3" }, false, false, 1500, 0.05, 0.5, nullptr, 0 },
	{ "Rush's topper", { "EXTRA BALL (FRONT LEFT) SWITCH", "ADVANCE TIME MACHINE (BACK LEFT) SWITCH", "MILLIONS (BACK RIGHT) SWITCH",
		"FRENZY (FRONT RIGHT) SWITCH" }, true, false, 4000, 0.04, 0.0, nullptr, 0, 1, { "MOTOR" } },
	{ "Munsters' clock", { "TOPPER HOME", "TOPPER HOUR" }, true, false, 12000, 0.012, 0.0, nullptr, 0,
		2, { nullptr, "TOPPER MOTOR", nullptr }, 255, 12 },
};

// The selected channels of a SetLEDMultiple2 payload: a single index, an explicit list (command bit
// 0x20, ended by the first byte with its high bit set), or grouped selectors (payload[0] bit 7 set:
// byte 1 is the start/end group span; the masks follow the span's grammar)
bool select_channels(uint8_t command, const uint8_t *payload, size_t length, unsigned channels, unsigned last_group,
	std::vector<lamp_ev> &events, size_t &used)
{
	if (!length) return false;
	size_t position = 1;
	events.clear();
	if (!(payload[0] & 0x80u)) {
		events.push_back({ payload[0], 0, 0 });
		if (command & 0x20u) {
			uint8_t item = 0;
			do {
				if (position >= length) return false;
				item = payload[position++];
				events.push_back({ uint16_t(item & 0x7fu), 0, 0 });
			} while (!(item & 0x80u));
		}
		for (const lamp_ev &e : events) if (e.channel >= channels) return false;
	} else {
		if (length < 2) return false;
		const unsigned start = payload[1] >> 4, end = payload[1] & 0x0fu;
		if (start > end || end > last_group) return false;
		const unsigned groups = end - start + 1;
		unsigned selectors = payload[0] & 0x3fu;
		const uint8_t default_mask = payload[0] & 0x40u ? 0xffu : 0x00u;
		position = 2;
		if (groups > 8) {
			if (command & 0x20u) {
				if (position >= length) return false;
				selectors |= unsigned(payload[position++]) << 4;
			} else {
				selectors |= 0xff0u;
			}
		}
		for (unsigned offset = 0; offset < groups; offset++) {
			// a short span always carries its endpoint masks; a long one selects each mask
			const bool explicit_mask = groups > 8 ? (selectors & (1u << offset)) != 0
				: offset == 0 || offset == groups - 1 || (selectors & (1u << (offset - 1))) != 0;
			uint8_t mask = default_mask;
			if (explicit_mask) {
				if (position >= length) return false;
				mask = payload[position++];
			}
			for (unsigned bit = 0; bit < 8; bit++)
				if (mask & (1u << bit)) events.push_back({ uint16_t((start + offset) * 8 + bit), 0, 0 });
		}
	}
	used = position;
	return true;
}

// 0x80-0xbf: brightness (command bits 0-1), timing mode (bits 2-4), index list / selector control
// (bit 5); the embedded-bank form is mode 0x10
bool parse_multiple2(uint8_t command, const uint8_t *payload, size_t length, unsigned channels, std::vector<lamp_ev> &events)
{
	if (!length) return false;
	uint8_t mode = command & 0x1cu;
	uint16_t base = 0;
	unsigned local_channels = channels;
	if (mode == 0x10u) {
		// the 1.43 pin node refuses the reserved low bits and a nested mode escape; a strip
		// board uses the bank number in the high bits for its channels past 96
		if ((payload[0] & 3u) || (payload[0] & 0x1cu) == 0x10u) return false;
		const unsigned bank = payload[0] >> 5;
		if (bank * PIN_CHANNELS >= channels) return false;
		base = uint16_t(bank * PIN_CHANNELS);
		local_channels = std::min<unsigned>(PIN_CHANNELS, channels - base);
		mode = payload[0] & 0x1cu;
		payload++;
		length--;
	}
	size_t position = 0;
	if (!select_channels(command, payload, length, local_channels, local_channels / 8 - 1, events, position)) return false;
	const size_t selected = events.size();
	const bool grouped = (payload[0] & 0x80u) != 0;
	const uint8_t *bits = nullptr;
	if (grouped && (mode & 0x08u)) {
		const size_t packed = (selected + 7) / 8;
		if (packed > length - position) return false;
		bits = payload + position;
		position += packed;
	}
	const unsigned brightness = command & 3u;
	const size_t level_bytes = brightness == 2 ? selected : brightness == 3 ? 1 : 0;
	const size_t level_reads = brightness == 2 ? selected : brightness == 3 ? 1 : 0;
	if (level_reads && (position > length || level_reads > length - position)) return false;
	for (size_t i = 0; i < selected; i++)
		events[i].level = brightness == 2 ? payload[position + i] : brightness == 3 ? payload[position] : brightness == 1 ? 255 : 0;
	position += level_bytes;
	uint8_t common = 0, alternate = 0;
	if (mode & 0x10u) {
		if (position >= length) return false;
		common = payload[position++];
	}
	if ((mode & 0x0cu) == 0x08u) {
		if (position >= length) return false;
		alternate = payload[position++];
	}
	for (size_t i = 0; i < selected; i++) {
		const bool overridden = bits && (bits[i / 8] & (1u << (i % 8)));
		events[i].time = common;
		if (mode == 0 || ((mode & 0x0cu) == 0x0cu && (!grouped || overridden))) {
			if (position >= length) return false;
			events[i].time = payload[position++];
		} else if ((mode & 0x0cu) == 0x08u && overridden) {
			events[i].time = alternate;
		}
		events[i].channel = uint16_t(events[i].channel + base);
		if (events[i].channel >= channels) return false;
	}
	return true; // trailing bytes are ignored, as the original grammar does
}

// 0xc0-0xcf (a pin node): [first channel LE16][common time][levels...], or with common time 255 a
// [time, level] pair per channel
bool parse_contiguous(const uint8_t *payload, size_t length, unsigned channels, std::vector<lamp_ev> &events)
{
	if (length < 3) return false;
	const unsigned first = unsigned(payload[0]) | (unsigned(payload[1]) << 8);
	const uint8_t common = payload[2];
	const size_t tail = length - 3;
	if (common == 255 && (tail & 1)) return false;
	const size_t selected = common == 255 ? tail / 2 : tail;
	if (first >= channels || selected > channels - first) return false;
	events.clear();
	for (size_t i = 0; i < selected; i++) {
		lamp_ev e;
		e.channel = uint16_t(first + i);
		e.time = common == 255 ? payload[3 + 2 * i] : common;
		e.level = common == 255 ? payload[4 + 2 * i] : payload[3 + i];
		events.push_back(e);
	}
	return true;
}

int16_t read_s16(const uint8_t *p) { return int16_t(uint16_t(p[0]) | (uint16_t(p[1]) << 8)); }
uint16_t read_u16(const uint8_t *p) { return uint16_t(p[0]) | (uint16_t(p[1]) << 8); }
uint32_t read_u32(const uint8_t *p) { return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24); }

} // anonymous namespace

void spike3_outputs::start(std::function<void (const std::string &)> log)
{
	m_log = std::move(log);
	m_coils.clear();
	m_lamps.clear();
	m_counts.clear();
	m_dirty_lamps.clear();
	m_bad_led = 0;
	m_noted.clear();
	m_lookup_inv = nullptr;
	m_lookup_drivers = m_lookup_lamps = 0;
	m_driver_lookup.clear();
	m_lamp_lookup.clear();
	m_now_ns = 0;
	m_servo_slots.clear();
	m_masks.clear();
	m_timers.clear();
	m_strobes.clear();
	m_steppers.clear();
	m_motors.clear();
	m_motor_lines.clear();
	m_mech_seeds.clear();
	m_toys.clear();
	m_switch_state.clear();
	m_switched.clear();
	{
		std::lock_guard<std::mutex> lock(m_snapshot_mutex);
		m_mech_snapshot.clear();
	}
}

void spike3_outputs::build_mech_seeds(const spike3_inventory &inv)
{
	m_mech_seeds.clear();
	m_servo_slots.clear();
	for (const spike3_device_row &d : inv.drivers) {
		if (d.node < 0 || d.node > 31) continue;
		const int cls = driver_class(d.name, d.node);
		const bool pokemon = pokemon_servos && d.node == 10 && (d.bit == 6 || d.bit == 7);
		if (cls < 0 && !pokemon) continue;
		const int kind = cls < 0 ? MECH_SERVO : cls;
		if (kind == MECH_SERVO) m_servo_slots.insert(uint8_t(d.node));
		mech_seed s;
		s.kind = kind;
		s.slot = uint8_t(d.node);
		s.channel = uint16_t(d.bit);
		s.key = (uint32_t(d.node) << 8) | uint8_t(d.bit);
		s.manual_id = d.manual_id;
		s.name = d.name;
		s.topper = d.node >= 12;
		s.rank = kind == MECH_MOTOR || kind == MECH_SERVO ? 0 : kind == MECH_STEPPER ? 1 : 3;
		// A stepper row named SERVO (Kiki's stepper profile kind) is still a stepper in our model
		if (has_token(upper(d.name), "STEPPER")) { s.kind = MECH_STEPPER; s.rank = 1; }
		m_mech_seeds.push_back(std::move(s));
	}
}

void spike3_outputs::build_toys(const spike3_inventory &inv)
{
	m_toys.clear();
	const char *off = std::getenv("SPIKE3_TOYS");
	if (off && *off == '0') return;
	std::set<uint32_t> claimed;
	for (const toy_rule &r : toy_rules) {
		toy t;
		t.name = r.name;
		size_t count = 0;
		while (count < 8 && r.places[count]) count++;
		bool all = true;
		for (size_t i = 0; i < count && all; i++) {
			const spike3_device_row *at = nullptr;
			for (const spike3_device_row &s : inv.switches)
				if (row_upper(s) == r.places[i] && (!i || s.node == t.node)) { at = &s; break; }
			if (!at) { all = false; break; }
			t.node = uint8_t(at->node);
			t.places.push_back({ uint8_t(at->bit), r.loop ? double(i) / double(count) : count > 1 ? double(i) / double(count - 1) : 0.0 });
		}
		if (!all || !count) continue;
		if (r.repeat && count == 2) {
			t.repeat = r.repeat;
			const uint8_t second = t.places[1].first;
			t.places.pop_back();
			for (int k = 0; k < r.repeat; k++) t.places.push_back({ second, double(k) / double(r.repeat) });
		}
		bool taken = false;
		for (const auto &p : t.places) taken = taken || claimed.count((uint32_t(t.node) << 8) | p.first) != 0;
		if (taken) continue;
		if (r.drive != 0) {
			t.drive = r.drive == 1 ? TOY_COIL : TOY_LINES;
			bool have = true, first = true;
			for (int k = 0; k < 3 && have; k++) {
				if (!r.out[k]) continue;
				const spike3_device_row *o = nullptr;
				const std::vector<spike3_device_row> &rows = r.drive == 1 ? inv.drivers : inv.lamps;
				for (const spike3_device_row &c : rows)
					if (row_upper(c) == r.out[k] && (first || c.node == t.out_node)) { o = &c; break; }
				if (!o) { have = false; break; }
				t.out_node = uint8_t(o->node);
				t.out[k] = int16_t(o->bit);
				first = false;
			}
			if (!have || (r.drive == 1 && t.out[0] < 0) || (r.drive == 2 && t.out[1] < 0)) continue;
		}
		for (const auto &p : t.places) claimed.insert((uint32_t(t.node) << 8) | p.first);
		if (r.lock)
			for (const spike3_device_row &s : inv.switches)
				if (s.node == t.node && row_upper(s) == r.lock) { t.lock = int8_t(s.bit); t.lock_ns = uint64_t(r.lock_ms) * 1000000; }
		t.loop = r.loop;
		t.open_at_place = r.open_at_place;
		t.travel_ns = uint64_t(r.travel_ms) * 1000000;
		t.ref_power = r.drive == 1 ? 0 : r.ref_power;
		t.half = r.half;
		t.x = r.start;
		if (const char *at = std::getenv("SPIKE3_TOYS_AT"); at && *at) t.x = std::clamp(std::atof(at), 0.0, 1.0);
		t.at_ns = 0;
		t.rest_ns = 0;
		m_toys.push_back(std::move(t));
	}
}

void spike3_outputs::ensure_lookup(const spike3_inventory &inv)
{
	if (m_lookup_inv == &inv && m_lookup_drivers == inv.drivers.size() && m_lookup_lamps == inv.lamps.size())
		return;
	m_lookup_inv = &inv;
	m_lookup_drivers = inv.drivers.size();
	m_lookup_lamps = inv.lamps.size();
	m_driver_lookup.assign(65536, -1);
	m_lamp_lookup.assign(32u * WIDE_CHANNELS, -1);
	for (size_t i = 0; i < inv.drivers.size(); i++) {
		const auto &d = inv.drivers[i];
		if (d.node >= 0 && d.node < 256 && d.bit >= 0 && d.bit < 256) m_driver_lookup[(uint32_t(d.node) << 8) | d.bit] = int32_t(i);
	}
	for (size_t i = 0; i < inv.lamps.size(); i++) {
		const auto &d = inv.lamps[i];
		if (d.node >= 0 && d.node < 32 && d.bit >= 0 && d.bit < int(WIDE_CHANNELS))
			m_lamp_lookup[(uint32_t(d.node) * WIDE_CHANNELS) | uint32_t(d.bit)] = int32_t(i);
	}
	build_mech_seeds(inv);
	build_toys(inv);
}

void spike3_outputs::set_game_held(const std::vector<std::pair<uint8_t, uint8_t>> &drivers)
{
	m_held_drivers.clear();
	for (const auto &d : drivers) m_held_drivers.insert((uint32_t(d.first) << 8) | d.second);
	for (auto &e : m_coils) e.second.game_held = m_held_drivers.count(uint32_t(e.first)) != 0;
}

spike3_outputs::coil &spike3_outputs::coil_for(const spike3_inventory &inv, uint8_t slot, uint8_t index, uint64_t now_ns)
{
	// the board's DR index is the inventory's driver row for that board and position
	ensure_lookup(inv);
	const uint32_t addr_key = (uint32_t(slot) << 8) | index;
	const int32_t row = m_driver_lookup[addr_key];
	if (row >= 0 && size_t(row) < inv.drivers.size()) {
		const spike3_device_row &d = inv.drivers[size_t(row)];
		coil &c = m_coils[int(addr_key)];
		if (c.slot < 0) {
			c.slot = int(slot);
			c.manual_id = d.manual_id;
			c.node = d.node;
			c.bit = d.bit;
			c.name = d.name;
			c.servo = driver_class(d.name, d.node) == MECH_SERVO ||
				(pokemon_servos && slot == 10 && (index == 6 || index == 7));
		}
		c.game_held = m_held_drivers.count(addr_key) != 0;
		c.last_ns = now_ns;
		return c;
	}
	const std::string key = "coil-nf-" + std::to_string(slot) + "-" + std::to_string(index);
	if (m_noted.insert(key).second && m_log) {
		char text[96];
		std::snprintf(text, sizeof(text), "outputs: slot %u driver %u is no driver of the inventory", unsigned(slot), unsigned(index));
		m_log(text);
	}
	static coil none;
	return none;
}

spike3_outputs::lamp &spike3_outputs::lamp_for(const spike3_inventory &inv, uint8_t slot, uint16_t channel, uint64_t now_ns)
{
	static lamp none;
	none.node = -1;
	none.updates = 0;
	if (slot >= 32 || channel >= WIDE_CHANNELS) return none;
	ensure_lookup(inv);
	const uint32_t key = uint32_t(slot) * WIDE_CHANNELS | channel;
	const int32_t row = m_lamp_lookup[key];
	if (row >= 0 && size_t(row) < inv.lamps.size()) {
		const spike3_device_row &d = inv.lamps[size_t(row)];
		lamp &l = m_lamps[d.manual_id];
		if (!l.updates) {
			l.manual_id = d.manual_id;
			l.node = d.node;
			l.bit = d.bit;
			l.name = d.name;
		}
		l.initial = l.at(now_ns);
		l.last_ns = now_ns;
		return l;
	}
	return none;
}

int spike3_outputs::coil_level_at(const coil &c, uint64_t now_ns) const
{
	if (c.slot >= 0) {
		const auto mit = m_masks.find(uint8_t(c.slot));
		if (mit != m_masks.end() && c.bit >= 0 && c.bit < 16 && (mit->second & (1u << c.bit))) return 0;
	}
	if (c.servo) {
		if (!c.servo_active) return 0;
		return c.servo_target;
	}
	return c.latched ? c.latch_level : now_ns < c.until_ns ? c.drive : now_ns < c.hold_until_ns ? c.hold_drive : c.held ? c.rule_hold_level : 0;
}

int spike3_outputs::led_level_at(uint8_t slot, uint16_t channel, uint64_t now_ns) const
{
	if (slot >= 32 || channel >= WIDE_CHANNELS) return 0;
	const uint32_t key = uint32_t(slot) * WIDE_CHANNELS | channel;
	const int32_t row = (key < m_lamp_lookup.size()) ? m_lamp_lookup[key] : -1;
	if (row < 0) return 0;
	// The lookup stores the inventory row, whose manual id is the lamp's key in m_lamps
	// (ensure_lookup built both together). We cannot reach inv here, so remember the row id in
	// the lookup path: the manual id is also available through the lamp table; search is small.
	for (const auto &e : m_lamps) {
		const lamp &l = e.second;
		if (l.node == int(slot) && l.bit == int(channel)) return l.at(now_ns);
	}
	return 0;
}

bool spike3_outputs::switch_closed(uint8_t slot, uint8_t bit) const
{
	const auto it = m_switch_state.find((uint32_t(slot) << 8) | bit);
	return it != m_switch_state.end() && it->second;
}

bool spike3_outputs::motor_input_active(uint8_t slot, uint8_t raw) const
{
	if (!(raw & 0x40)) return false;
	const bool closed = switch_closed(slot, uint8_t(raw & 0x3f));
	const bool want_open = (raw & 0x80) != 0;
	return closed != want_open;
}

int spike3_outputs::motor_drive_at(const motor &m, uint64_t now_ns) const
{
	if (m.pair) return m.level ? 1 : 0;
	if (m.magnet) return 0;
	if (!m.drive) return 0;
	if (m.settling) return now_ns < m.settle1_end_ns ? m.drive : 0;
	if (now_ns >= m.run_end_ns) return 0;
	const uint8_t slot = uint8_t(m.slot);
	if (m.drive < 0 && motor_input_active(slot, m.raw_a)) return 0;
	if (m.drive > 0 && motor_input_active(slot, m.raw_b)) return 0;
	if (m.raw_until && motor_input_active(slot, m.raw_until)) return 0;
	return m.drive;
}

void spike3_outputs::set_synth_switch(uint8_t slot, uint8_t bit, bool closed, uint64_t now_ns) const
{
	const uint32_t key = (uint32_t(slot) << 8) | bit;
	const auto it = m_switch_state.find(key);
	if (it != m_switch_state.end() && it->second == closed) return;
	m_switch_state[key] = closed;
	(void)now_ns;
	if (on_switch) on_switch(slot, bit, closed);
}

void spike3_outputs::toy_attach(uint32_t key, motor &m, uint64_t now_ns, int8_t target)
{
	if (m.toy >= 0 || m.magnet || m.pair) return;
	const uint8_t slot = uint8_t(key >> 8);
	for (size_t i = 0; i < m_toys.size(); i++) {
		toy &t = m_toys[i];
		if (t.drive != TOY_CHANNEL || t.node != slot || (t.key != UINT32_MAX && t.key != key)) continue;
		bool named = false;
		for (const auto &p : t.places)
			named = named || (m.input_a >= 0 && p.first == uint8_t(m.input_a)) ||
				(m.input_b >= 0 && p.first == uint8_t(m.input_b)) || (target >= 0 && p.first == uint8_t(target));
		if (!named) continue;
		t.key = key;
		t.at_ns = now_ns;
		t.rest_ns = 0;
		m.toy = int(i);
		toy_switches(t, now_ns);
		return;
	}
}

int spike3_outputs::toy_drive_at(const toy &t, uint64_t now_ns) const
{
	if (t.drive == TOY_COIL) {
		if (t.out[0] < 0) return 0;
		const auto it = m_coils.find(int((uint32_t(t.out_node) << 8) | uint8_t(t.out[0])));
		return it != m_coils.end() && coil_level_at(it->second, now_ns) ? 1 : 0;
	}
	if (t.drive == TOY_LINES) {
		if (t.out[0] >= 0 && !led_level_at(t.out_node, uint16_t(t.out[0]), now_ns)) return 0;
		const bool b = t.out[1] >= 0 && led_level_at(t.out_node, uint16_t(t.out[1]), now_ns) != 0;
		const bool a = t.out[2] >= 0 && led_level_at(t.out_node, uint16_t(t.out[2]), now_ns) != 0;
		return a == b ? 0 : b ? 1 : -1;
	}
	if (t.key == UINT32_MAX) return 0;
	const auto it = m_motors.find(int(t.key));
	if (it == m_motors.end()) return 0;
	return motor_drive_at(it->second, now_ns);
}

void spike3_outputs::toy_switches(const toy &t, uint64_t now_ns) const
{
	bool at_place = false;
	const auto within = [&t](double place, double half) {
		double d = std::fabs(t.x - place);
		if (t.loop) d = std::min(d, 1.0 - d);
		return d <= half + 1e-9;
	};
	for (size_t i = 0; i < t.places.size(); i++) {
		const auto &p = t.places[i];
		if (t.repeat && i > 1) break;
		bool made = within(p.second, t.repeat && !i ? 2.0 * t.half : t.half);
		if (t.repeat && i)
			for (size_t k = i + 1; k < t.places.size() && !made; k++) made = within(t.places[k].second, t.half);
		at_place = at_place || made;
		const bool closed = made != t.open_at_place;
		if (switch_closed(t.node, p.first) != closed) set_synth_switch(t.node, p.first, closed, now_ns);
	}
	if (t.lock >= 0) {
		const bool closed = at_place && t.rest_ns != UINT64_MAX && now_ns >= t.rest_ns + t.lock_ns;
		if (switch_closed(t.node, uint8_t(t.lock)) != closed) set_synth_switch(t.node, uint8_t(t.lock), closed, now_ns);
	}
}

void spike3_outputs::toys_tick(uint64_t now_ns) const
{
	constexpr uint64_t TICK_NS = 1000000;
	for (const toy &ct : m_toys) {
		toy &t = const_cast<toy &>(ct);
		if (t.at_ns > now_ns) t.at_ns = now_ns;
		while (t.at_ns < now_ns) {
			const int d = toy_drive_at(t, t.at_ns);
			if (!d) {
				if (t.rest_ns == UINT64_MAX) t.rest_ns = t.at_ns;
				t.at_ns = now_ns;
				break;
			}
			const uint64_t step = std::min<uint64_t>(TICK_NS, now_ns - t.at_ns);
			double travel = double(t.travel_ns), drive = double(d);
			if (t.drive == TOY_CHANNEL) {
				const auto mit = m_motors.find(int(t.key));
				if (mit == m_motors.end()) { t.at_ns = now_ns; break; }
				const motor &m = mit->second;
				if (m.drive && !m.settling && t.at_ns < m.run_end_ns) {
					if (t.ref_power) {
						// The board drives its line at power + 1 of 256 and fades in over the set-up's
						// soft start (16 ms a unit); nothing under 7 (Spike2 toy_run / motor_drive).
						travel *= double(t.ref_power + 1) / double(m.power + 1);
						const uint64_t soft_ns = uint64_t(m.accel) * 16000000ull;
						const uint64_t into = t.at_ns + step / 2 - std::min(t.at_ns, m.run_start_ns);
						if (soft_ns && into < soft_ns) drive *= double(into) / double(soft_ns);
						if (m.power < 7) drive = 0.0;
					}
				} else {
					if (t.rest_ns == UINT64_MAX) t.rest_ns = t.at_ns;
					t.at_ns = now_ns;
					break;
				}
			} else if (t.ref_power && t.drive == TOY_LINES) {
				const int idx = d > 0 ? 1 : 2;
				const int lvl = t.out[idx] >= 0 ? led_level_at(t.out_node, uint16_t(t.out[idx]), t.at_ns) : 0;
				travel *= double(t.ref_power + 1) / double(lvl + 1);
			}
			t.x += drive * double(step) / std::max(1.0, travel);
			t.x = t.loop ? t.x - std::floor(t.x) : std::clamp(t.x, 0.0, 1.0);
			t.rest_ns = UINT64_MAX;
			t.at_ns += step;
			toy_switches(t, t.at_ns);
		}
		toy_switches(t, now_ns);
	}
}

int spike3_outputs::stepper_position(const stepper &s, uint64_t now_ns) const
{
	int32_t at = s.to;
	if (now_ns < s.end_ns && s.end_ns > s.start_ns)
		at = s.from + int32_t(double(s.to - s.from) * double(now_ns - s.start_ns) / double(s.end_ns - s.start_ns));
	return s.turning ? at : std::clamp(at, 0, s.length);
}

bool spike3_outputs::stepper_at_limit(const stepper &s, int side, int32_t position) const
{
	if (s.turning) return ((position % STEPS_PER_TURN) + STEPS_PER_TURN) % STEPS_PER_TURN < OPTO_STEPS;
	return side ? position >= s.length : position <= 0;
}

void spike3_outputs::stepper_move(stepper &s, int32_t to, uint64_t duration_ns, uint64_t now_ns)
{
	s.from = stepper_position(s, now_ns);
	s.to = s.turning ? to : std::clamp(to, 0, s.length);
	s.start_ns = now_ns;
	s.end_ns = now_ns + (s.to != s.from ? std::max<uint64_t>(duration_ns, 1000000) : 0);
	s.homing = s.stopped = false;
	s.settled_ns = std::max(s.end_ns, now_ns) + STATUS_SETTLE_NS;
}

void spike3_outputs::stepper_home(stepper &s, uint8_t dir, uint64_t now_ns)
{
	const int side = dir ? 0 : 1, sign = dir ? -1 : 1;
	const int32_t at = stepper_position(s, now_ns);
	int32_t steps = s.home_distance;
	if (s.limit[side] >= 0) {
		if (s.turning) {
			const int32_t in_turn = ((at % STEPS_PER_TURN) + STEPS_PER_TURN) % STEPS_PER_TURN;
			steps = std::min<int32_t>(steps, stepper_at_limit(s, side, at) ? 0 :
				sign > 0 ? STEPS_PER_TURN - in_turn : in_turn - (OPTO_STEPS - 1));
		} else {
			steps = std::min<int32_t>(steps, sign > 0 ? s.length - at : at);
		}
	}
	steps = std::max<int32_t>(steps, 0);
	stepper_move(s, at + sign * steps, uint64_t(steps) * 1000000000ull / std::max<uint32_t>(s.home_speed, 1), now_ns);
	s.homing = steps > 0;
}

void spike3_outputs::run_stepper_switches(uint64_t now_ns) const
{
	for (const auto &it : m_steppers) {
		const stepper &s = it.second;
		const int32_t at = stepper_position(s, now_ns);
		for (int side = 0; side < 2; side++)
			if (s.limit[side] >= 0) {
				const bool closed = stepper_at_limit(s, side, at);
				if (switch_closed(uint8_t(s.slot), uint8_t(s.limit[side])) != closed)
					set_synth_switch(uint8_t(s.slot), uint8_t(s.limit[side]), closed, now_ns);
			}
	}
}

bool spike3_outputs::stepper_status(uint8_t slot, uint8_t channel, uint64_t now_ns, int &position, uint16_t &progress, uint8_t &flags)
{
	position = 0;
	progress = 0;
	flags = 0;
	const auto it = m_steppers.find((uint32_t(slot) << 8) | channel);
	if (it == m_steppers.end()) return false;
	stepper &s = it->second;
	const int32_t at = stepper_position(s, now_ns);
	const uint32_t whole = uint32_t(std::abs(at - s.from)) * 256u;
	progress = uint16_t(whole >> 16);
	position = at;
	const bool moving = now_ns < s.end_ns && s.end_ns > s.start_ns;
	bool at_limit = false;
	for (int side = 0; side < 2; side++) at_limit |= s.limit[side] >= 0 && stepper_at_limit(s, side, at);
	flags = uint8_t((s.set_up ? 0x01 : 0) | (moving ? 0x02 : 0) | (at_limit ? 0x04 : 0) | (s.refused ? 0x20 : 0) |
		(moving && s.homing ? 0x40 : 0) | (!moving && !s.stopped ? 0x80 : 0));
	s.refused = false;
	return true;
}

void spike3_outputs::frame(const spike3_inventory &inv, uint8_t slot, const uint8_t *inner, size_t len, uint64_t now_ns)
{
	if (len < 2) return;
	m_now_ns = now_ns;
	ensure_lookup(inv);
	toys_tick(now_ns);
	const uint8_t cmd = inner[0];
	const uint64_t payload_len = len - 2; // without the command and the checksum
	const uint8_t *data = inner + 1;
	switch (cmd) {
	case 0x40: {
		if (payload_len < 1) return;
		const uint8_t index = inner[1];
		coil &c = coil_for(inv, slot, index, now_ns);
		int hold_ms = 0;
		if (payload_len >= 9) {
			const int kick_ms = int(inner[3]) | (int(inner[4]) << 8);
			hold_ms = int(inner[6]) | (int(inner[7]) << 8);
			// The 1 ms power-on continuity test must not eject a ball.
			if (kick_ms + hold_ms <= 2) return;
			if (c.servo && inner[2] == 0xffu) {
				c.servo_active = false;
				c.servo_target = 0;
				c.level = c.hold_drive = c.drive = 0;
				c.duration = 0;
				c.until_ns = c.hold_until_ns = now_ns;
				c.latched = c.held = false;
				c.fires++;
				break;
			}
			if (c.servo) { c.servo_active = true; c.servo_target = inner[2]; }
			c.pattern_active = false;
			c.duration = kick_ms;
			c.level = inner[2];
			c.hold_drive = inner[5];
			// Kiki's game_held_driver_addresses: a long CoilTrigger's fire duration is 0 (no
			// auto-expiry): the driver stays at its fire level (kick level, else hold level) until
			// the game's explicit 0x4D CoilStop. A zero-level long write releases it.
			if (c.game_held) {
				const int level = c.level ? c.level : c.hold_drive;
				c.latched = level != 0;
				c.latch_level = level;
				c.drive = 0;
				c.until_ns = c.hold_until_ns = 0;
				c.held = false;
				c.fires++;
				if (on_pulse && level) on_pulse(c.name);
				break;
			}
		} else if (payload_len == 1) {
			c.pattern_active = false;
			c.duration = c.rule_pulse_ticks ? c.rule_pulse_ticks : 32;
			c.level = c.rule_pulse_ticks ? c.rule_pulse_level : 255;
			c.hold_drive = 0;
		} else return;
		c.fires++;
		c.drive = c.level;
		c.until_ns = now_ns + uint64_t(c.duration) * 1000000;
		c.hold_until_ns = c.until_ns + uint64_t(hold_ms) * 1000000;
		c.held = false;
		if (on_pulse && c.level) on_pulse(c.name);
		break;
	}
	case 0x45: { // CoilShiftData / servo duty
		if (payload_len < 4) return;
		const uint8_t index = inner[1];
		const uint16_t count = uint16_t(inner[2]) | (uint16_t(inner[3]) << 8);
		const uint8_t repeat = inner[4];
		const int duration = count >= 1 && count <= 1000 ? int(count) : 120;
		coil &c = coil_for(inv, slot, index, now_ns);
		c.pattern_active = true;
		c.pattern_count = count;
		c.pattern_repeat = repeat;
		c.duration = duration;
		c.level = repeat;
		c.drive = repeat;
		c.hold_drive = 0;
		c.until_ns = now_ns + uint64_t(duration) * 1000000;
		c.hold_until_ns = c.until_ns;
		c.latched = c.held = false;
		c.fires++;
		if (c.servo) {
			c.servo_active = repeat != 0;
			c.servo_target = repeat;
		}
		if (on_pulse && repeat) on_pulse(c.name);
		break;
	}
	case 0x46: // CoilSetMask: little-endian inhibit configuration, never an energised bitmap
		if (payload_len >= 2) m_masks[slot] = uint16_t(inner[1]) | (uint16_t(inner[2]) << 8);
		break;
	case 0x42: { // servo strobe on a servo node; pin-node PWM timer configuration otherwise
		if (m_servo_slots.count(slot)) {
			int level = 0, pwm = 0;
			uint32_t on_time = 0;
			if (payload_len >= 6) {
				on_time = read_u32(inner + 1);
				level = inner[5];
				pwm = inner[6];
			} else if (payload_len == 4) {
				on_time = uint32_t(inner[1]) | (uint32_t(inner[2]) << 8);
				level = inner[3];
				pwm = inner[4];
			} else {
				// len5 release (or malformed): no drive
				level = 0;
			}
			m_strobes[slot] = { level, level ? now_ns + uint64_t(on_time) * 1000000ull : 0 };
			(void)pwm;
		} else if (payload_len >= 4) {
			m_timers[slot] = read_u32(inner + 1);
		}
		break;
	}
	case 0x50: { // paired AC motor (3 bytes) or magnet sensor board mode block (6 bytes)
		if (payload_len >= 6) {
			const uint32_t key = uint32_t(slot) << 8;
			motor &m = m_motors[int(key)];
			if (m.slot < 0) {
				m.key = key;
				m.slot = slot;
				m.channel = 0;
				m.magnet = true;
				for (const spike3_device_row &d : inv.drivers)
					if (d.node == slot && driver_class(d.name, d.node) == MECH_MAGNET) {
						m.manual_id = d.manual_id;
						m.name = d.name;
						m.channel = uint16_t(d.bit);
						break;
					}
			}
			m.magnet_mode = inner[1];
			(void)data;
		} else if (payload_len >= 3) {
			const uint8_t a = inner[1], b = inner[2], en = inner[3];
			// The 0x50 phase indexes are one byte each (the wide strips are addressed by other commands).
			const uint32_t key = (uint32_t(slot) << 8) | a;
			motor &m = m_motors[int(key)];
			if (m.slot < 0) {
				m.key = key;
				m.slot = slot;
				m.channel = a;
				m.pair = true;
				m.channel_b = b;
				const int32_t ra = m_lamp_lookup[(uint32_t(slot) * WIDE_CHANNELS) | a];
				const int32_t rb = m_lamp_lookup[(uint32_t(slot) * WIDE_CHANNELS) | b];
				const int32_t row = ra >= 0 ? ra : rb;
				if (row >= 0 && size_t(row) < inv.lamps.size()) {
					m.manual_id = inv.lamps[size_t(row)].manual_id;
					m.name = inv.lamps[size_t(row)].name;
				}
			}
			m.channel_b = b;
			m.level = en ? 255 : 0;
			m.position = m.level;
			m.drive = en ? 1 : 0;
			m_motor_lines.insert(uint32_t(slot) * WIDE_CHANNELS + a);
			m_motor_lines.insert(uint32_t(slot) * WIDE_CHANNELS + b);
			for (uint8_t ch : { a, b }) {
				lamp &l = lamp_for(inv, slot, ch, now_ns);
				if (l.node < 0) continue;
				l.level = en ? 255 : 0;
				l.time = 0;
				l.updates++;
				l.last_ns = now_ns;
			}
		}
		break;
	}
	case 0x32: { // stepper set-up (tmc5041node 19 bytes, or a pinnode's shorter form)
		if (payload_len < 6 || inner[1] > 5) break;
		const uint8_t ch = inner[1];
		stepper &s = m_steppers[(uint32_t(slot) << 8) | ch];
		if (s.slot < 0) {
			s.key = (uint32_t(slot) << 8) | ch;
			s.slot = slot;
			s.channel = ch;
			for (const spike3_device_row &d : inv.drivers)
				if (d.node == slot && uint8_t(d.bit) == ch && has_token(upper(d.name), "STEP")) {
					s.manual_id = d.manual_id;
					s.name = d.name;
					break;
				}
			if (s.manual_id == 0)
				for (const mech_seed &seed : m_mech_seeds)
					if (seed.kind == MECH_STEPPER && seed.slot == slot && seed.channel == ch) {
						s.manual_id = seed.manual_id;
						s.name = seed.name;
						break;
					}
		}
		if (payload_len >= 6 && payload_len < 18 && ch <= 4) {
			s.pinnode = s.turning = s.replace = true;
			s.length = 0;
			s.home_distance = 0x7fff;
			s.home_speed = PINNODE_STEPS_PER_S;
			s.limit[0] = s.limit[1] = (inner[6] & 0x40) ? int8_t(inner[6] & 0x3f) : int8_t(-1);
			s.set_up = true;
		} else if (payload_len >= 18 && ch <= 5) {
			s.home_distance = read_u16(inner + 3);
			s.home_speed = read_u32(inner + 9);
			s.replace = inner[18] != 0;
			for (int side = 0; side < 2; side++) {
				const uint8_t bb = inner[5 + side];
				s.limit[side] = (bb & 0x40) && ((bb & 0x3f) >> 1) == ch ? int8_t(bb & 0x3f) : int8_t(-1);
			}
			s.turning = s.home_distance == 0x7fff;
			s.length = s.turning ? 0 : s.home_distance;
			const int8_t named = s.limit[0] >= 0 ? s.limit[0] : s.limit[1];
			for (const spike3_device_row &sw : inv.switches)
				if (sw.node == slot && named >= 0 && sw.bit == named && row_upper(sw) == "HOURGLASS") {
					s.turning = true;
					s.length = 0;
				}
			s.set_up = true;
		}
		run_stepper_switches(now_ns);
		break;
	}
	case 0x31: { // stepper relative move
		if (payload_len < 3 || inner[1] > 5) break;
		const uint8_t ch = inner[1];
		stepper &s = m_steppers[(uint32_t(slot) << 8) | ch];
		if (s.slot < 0) {
			s.key = (uint32_t(slot) << 8) | ch;
			s.slot = slot;
			s.channel = ch;
			s.set_up = true;
			s.length = 32767;
		}
		const uint64_t now = now_ns;
		const bool moving = now < s.end_ns && s.end_ns > s.start_ns;
		if (moving && !s.replace) { s.refused = true; break; }
		const int32_t distance = read_s16(inner + 2);
		const int32_t n = int32_t(payload_len);
		double v, a, d;
		if (s.pinnode) {
			v = n >= 5 ? read_u16(inner + 4) * 1000.0 / 65536.0 : double(PINNODE_STEPS_PER_S);
			a = n >= 7 ? read_u16(inner + 6) * 1e6 / (65536.0 * 256.0) : 0;
			d = n >= 9 ? read_u16(inner + 8) * 1e6 / (65536.0 * 256.0) : a;
			v = std::max(v, 1.0);
		} else if (n >= 15) {
			v = std::max<uint32_t>(read_u32(inner + 4), 1);
			a = read_u32(inner + 8);
			d = read_u32(inner + 12);
		} else {
			v = 200.0;
			a = d = 0;
		}
		const double steps = std::abs(distance);
		double t;
		if (!a || !d) t = steps / v;
		else if (v * v / (2 * a) + v * v / (2 * d) <= steps) t = v / a + v / d + (steps - v * v / (2 * a) - v * v / (2 * d)) / v;
		else { v = std::sqrt(2 * steps * a * d / (a + d)); t = v / a + v / d; }
		stepper_move(s, stepper_position(s, now) + distance, uint64_t(t * 1e9), now);
		break;
	}
	case 0x34: { // stepper home
		if (payload_len < 1 || inner[1] > 5) break;
		const uint8_t ch = inner[1];
		stepper &s = m_steppers[(uint32_t(slot) << 8) | ch];
		if (s.slot < 0) {
			s.key = (uint32_t(slot) << 8) | ch;
			s.slot = slot;
			s.channel = ch;
			s.set_up = true;
			s.turning = true;
			s.home_distance = 0x7fff;
			s.home_speed = PINNODE_STEPS_PER_S;
		}
		const bool moving = now_ns < s.end_ns && s.end_ns > s.start_ns;
		if (moving && !s.replace) { s.refused = true; break; }
		stepper_home(s, payload_len >= 2 ? inner[2] : 0, now_ns);
		break;
	}
	case 0x33: { // stepper stop
		if (payload_len < 1 || inner[1] > 5) break;
		const auto it = m_steppers.find((uint32_t(slot) << 8) | inner[1]);
		if (it == m_steppers.end()) break;
		stepper &s = it->second;
		if (now_ns < s.end_ns && s.end_ns > s.start_ns) {
			s.from = s.to = stepper_position(s, now_ns);
			s.end_ns = now_ns;
			s.homing = false;
			s.stopped = true;
			s.settled_ns = now_ns + STATUS_SETTLE_NS;
		}
		break;
	}
	case 0x51: case 0x57: { // motor channel set-up
		if (payload_len < 3 || inner[1] > 15) break;
		const uint8_t ch = inner[1];
		motor &m = m_motors[(uint32_t(slot) << 8) | ch];
		if (m.slot < 0) {
			m.key = (uint32_t(slot) << 8) | ch;
			m.slot = slot;
			m.channel = ch;
		}
		m.raw_a = (inner[2] & 0x40) ? inner[2] : 0;
		m.raw_b = (inner[3] & 0x40) ? inner[3] : 0;
		m.raw_watch = (payload_len >= 4 && (inner[4] & 0x40)) ? inner[4] : 0;
		m.input_a = m.raw_a ? int8_t(m.raw_a & 0x3f) : int8_t(-1);
		m.input_b = m.raw_b ? int8_t(m.raw_b & 0x3f) : int8_t(-1);
		m.watch = m.raw_watch ? int8_t(m.raw_watch & 0x3f) : int8_t(-1);
		m.accel = payload_len >= 11 ? inner[11] : 0;
		m.decel = payload_len >= 12 ? inner[12] : 0;
		m.settle1 = payload_len >= 17 ? read_u16(inner + 16) : 0;
		m.settle2 = payload_len >= 19 ? read_u16(inner + 18) : 0;
		if (cmd == 0x51) { m.drive = 0; m.settling = false; m.run_end_ns = UINT64_MAX; }
		toy_attach(m.key, m, now_ns);
		break;
	}
	case 0x53: case 0x54: { // run toward A/B
		if (payload_len < 5 || inner[1] > 15) break;
		motor &m = m_motors[(uint32_t(slot) << 8) | inner[1]];
		if (m.slot < 0) { m.key = (uint32_t(slot) << 8) | inner[1]; m.slot = slot; m.channel = inner[1]; }
		m.drive = cmd == 0x53 ? -1 : 1;
		m.power = inner[2];
		const uint16_t ticks = read_u16(inner + 4);
		m.run_start_ns = now_ns;
		m.run_end_ns = ticks ? now_ns + uint64_t(ticks) * 1000000ull : UINT64_MAX;
		m.raw_until = 0;
		m.settling = false;
		break;
	}
	case 0x55: { // go to an input
		if (payload_len < 7 || inner[1] > 15) break;
		motor &m = m_motors[(uint32_t(slot) << 8) | inner[1]];
		if (m.slot < 0) { m.key = (uint32_t(slot) << 8) | inner[1]; m.slot = slot; m.channel = inner[1]; }
		if (m.toy < 0 && m.input_a < 0 && m.input_b < 0 && (inner[2] & 0x40))
			toy_attach(m.key, m, now_ns, int8_t(inner[2] & 0x3f));
		m.raw_until = (inner[2] & 0x40) ? inner[2] : 0;
		m.power = inner[4];
		const uint16_t ticks = read_u16(inner + 5);
		m.flags = inner[7];
		m.run_start_ns = now_ns;
		m.drive = (m.flags & 0x04) ? -1 : 1;
		m.run_end_ns = ticks ? now_ns + uint64_t(ticks) * 1000000ull : UINT64_MAX;
		m.settling = false;
		break;
	}
	case 0x5b: { // run to an end pattern
		if (payload_len < 7 || inner[1] > 15) break;
		motor &m = m_motors[(uint32_t(slot) << 8) | inner[1]];
		if (m.slot < 0) { m.key = (uint32_t(slot) << 8) | inner[1]; m.slot = slot; m.channel = inner[1]; }
		m.power = inner[4];
		const uint16_t ticks = read_u16(inner + 5);
		m.flags = inner[7];
		m.run_start_ns = now_ns;
		m.drive = (m.flags & 0x04) ? -1 : 1;
		m.run_end_ns = ticks ? now_ns + uint64_t(ticks) * 1000000ull : UINT64_MAX;
		m.raw_until = 0;
		m.settling = false;
		break;
	}
	case 0x58: { // timed run
		if (payload_len < 5 || inner[1] > 15) break;
		motor &m = m_motors[(uint32_t(slot) << 8) | inner[1]];
		if (m.slot < 0) { m.key = (uint32_t(slot) << 8) | inner[1]; m.slot = slot; m.channel = inner[1]; }
		m.power = inner[4];
		m.flags = inner[5];
		m.run_start_ns = now_ns;
		m.drive = (m.flags & 0x04) ? -1 : 1;
		const uint16_t ticks = read_u16(inner + 2);
		m.run_end_ns = ticks ? now_ns + uint64_t(ticks) * 1000000ull : UINT64_MAX;
		m.raw_until = 0;
		m.settling = false;
		break;
	}
	case 0x56: { // stop
		if (payload_len < 1 || inner[1] > 15) break;
		const auto it = m_motors.find((uint32_t(slot) << 8) | inner[1]);
		if (it != m_motors.end()) { it->second.drive = 0; it->second.settling = false; it->second.run_end_ns = 0; }
		break;
	}
	case 0x4d: // CoilStop: the driver's release
		if (payload_len >= 1) {
			coil &c = coil_for(inv, slot, inner[1], now_ns);
			c.stops++;
			c.drive = 0;
			c.until_ns = 0;
			c.hold_until_ns = 0;
			c.pattern_active = false;
			c.held = false;
			c.latched = false;
			c.latch_level = 0;
			if (c.servo) { c.servo_active = false; c.servo_target = 0; c.level = 0; }
		}
		break;
	case 0x41: { // CoilConfig: the driver's local rule (a 47/48-byte form), or its clear (one byte)
		if (payload_len < 1) return;
		coil &c = coil_for(inv, slot, inner[1], now_ns);
		if (payload_len == 1) {
			c.cleared++;
			c.rule_primary = c.rule_secondary = -1;
			c.held = false;
			c.drive = 0;
			c.until_ns = 0;
			c.hold_until_ns = 0;
			c.pattern_active = false;
			c.pattern_count = c.pattern_repeat = 0;
			c.latched = false;
			c.latch_level = 0;
			break;
		}
		if (payload_len >= 9) {
			c.rules++;
			c.rule_pulse_level = inner[2]; // payload[1] kick level
			c.rule_pulse_ticks = int(inner[3]) | (int(inner[4]) << 8); // payload[2..3], a 1 kHz node's ticks
			c.rule_hold_level = inner[5]; // payload[4]
		}
		if (payload_len >= 27) {
			// payload[23]: the primary reflex switch (low six bits) and its closed polarity (0x40);
			// payload[26]: the secondary / end-of-stroke contact (low six bits)
			const uint8_t prim = inner[24], sec = inner[27];
			c.rule_primary = int(prim & 0x3fu);
			c.rule_primary_closed = (prim & 0x40u) != 0;
			c.rule_secondary = int(sec & 0x3fu);
		}
		break;
	}
	default:
		m_counts[(uint32_t(cmd) << 8) | slot]++;
		apply_leds(inv, slot, cmd, inner + 1, len - 2, now_ns, PIN_CHANNELS);
		break;
	}
	run_stepper_switches(now_ns);
	publish_mech_snapshot();
}

bool spike3_outputs::apply_leds(const spike3_inventory &inv, uint8_t slot, uint8_t cmd, const uint8_t *payload,
	size_t length, uint64_t now_ns, unsigned channels)
{
	std::vector<lamp_ev> events;
	bool parsed = false;
	if (cmd >= 0x80 && cmd <= 0xbf) parsed = parse_multiple2(cmd, payload, length, channels, events);
	else if (cmd >= 0xc0 && cmd <= 0xcf) parsed = parse_contiguous(payload, length, channels, events);
	else return false;
	if (!parsed) {
		m_bad_led++;
		return false;
	}
	for (const lamp_ev &e : events) {
		if (m_motor_lines.count(uint32_t(slot) * WIDE_CHANNELS + e.channel)) continue;
		lamp &l = lamp_for(inv, slot, e.channel, now_ns);
		if (l.node < 0) continue;
		l.level = e.level;
		l.time = e.time;
		l.updates++;
	}
	return true;
}

void spike3_outputs::wide_frame(const spike3_inventory &inv, uint8_t slot, const uint8_t *inner, size_t len, uint64_t now_ns)
{
	if (len < 2) return;
	m_now_ns = now_ns;
	ensure_lookup(inv);
	const uint8_t cmd = inner[0];
	m_counts[(uint32_t(cmd) << 8) | slot]++;
	const bool ok = apply_leds(inv, slot, cmd, inner + 1, len - 2, now_ns, WIDE_CHANNELS);
	// A bridge 0x2f strip frame appends a pad byte after the node body; older captures omit the
	// final per-channel time byte when it is zero, so retry with the trailing pad as that byte.
	if (!ok && len >= 4 && cmd >= 0x80 && cmd <= 0xbf) {
		if (m_bad_led) m_bad_led--;
		apply_leds(inv, slot, cmd, inner + 1, len - 1, now_ns, WIDE_CHANNELS);
	}
}

// The node's local reflex (Kiki's nodebus_output.c reflex_primary_active / reflex_secondary_reached):
// a coil whose rule names this switch as its primary contact, with the switch reaching the rule's
// closed polarity, fires the rule's pulse; the end-of-stroke contact reaching it releases the hold
void spike3_outputs::switch_changed(const spike3_inventory &inv, uint8_t slot, uint8_t bit, bool closed, uint64_t now_ns)
{
	(void)inv;
	m_switch_state[(uint32_t(slot) << 8) | bit] = closed;
	for (auto &e : m_coils) {
		coil &c = e.second;
		if (c.node != int(slot) || !c.rules || c.rule_primary < 0) continue;
		if (c.rule_primary == int(bit) && closed == c.rule_primary_closed) {
			c.reflex_fires++;
			c.latched = false;
			c.latch_level = 0;
			c.hold_until_ns = 0;
			c.level = c.rule_pulse_level;
			c.duration = c.rule_pulse_ticks;
			c.drive = c.level;
			c.until_ns = now_ns + uint64_t(c.duration) * 1000000;
			c.held = c.rule_hold_level != 0;
		} else if (c.rule_primary == int(bit)) {
			c.held = false;
		}
		if (c.rule_secondary >= 0 && c.rule_secondary == int(bit) && closed) c.reflex_releases++;
		c.last_ns = now_ns;
	}
}

std::string spike3_outputs::summary() const
{
	if (m_coils.empty() && m_counts.empty()) return "outputs: none";
	std::string s = "outputs:";
	for (const auto &e : m_coils) {
		const coil &c = e.second;
		std::string m;
		if (c.fires) {
			m += " fired " + std::to_string(c.fires);
			if (c.level >= 0) m += " (level " + std::to_string(c.level) + ", " + std::to_string(c.duration) + " ms)";
		}
		if (c.stops) m += " stopped " + std::to_string(c.stops);
		if (c.rules) {
			m += " rules " + std::to_string(c.rules);
			if (c.rule_primary >= 0) {
				char r[128];
				if (c.rule_secondary >= 0)
					std::snprintf(r, sizeof(r), " (sw %d%s, pulse %d, %d ms, hold %d, eos %d)", c.rule_primary,
						c.rule_primary_closed ? " closed" : "", c.rule_pulse_level, c.rule_pulse_ticks, c.rule_hold_level, c.rule_secondary);
				else
					std::snprintf(r, sizeof(r), " (sw %d%s, pulse %d, %d ms, hold %d)", c.rule_primary,
						c.rule_primary_closed ? " closed" : "", c.rule_pulse_level, c.rule_pulse_ticks, c.rule_hold_level);
				m += r;
			}
		}
		if (c.cleared) m += " cleared " + std::to_string(c.cleared);
		if (c.reflex_fires) m += " reflex fires " + std::to_string(c.reflex_fires);
		if (c.reflex_releases) m += " eos reached " + std::to_string(c.reflex_releases);
		char head[160];
		std::snprintf(head, sizeof(head), " %s (%d-DR-%d, manual %u)%s;", c.name.c_str(), c.node, c.bit, unsigned(c.manual_id), m.c_str());
		s += head;
	}
	if (!m_counts.empty()) {
		std::string counts;
		for (const auto &e : m_counts) {
			char b[32];
			std::snprintf(b, sizeof(b), " %02x/slot%u x%llu", unsigned(e.first >> 8), unsigned(e.first & 0xff), (unsigned long long)e.second);
			counts += b;
		}
		char head[96];
		std::snprintf(head, sizeof(head), " lamp writes (grammar refused %zu):", m_bad_led);
		s += head + counts;
	}
	if (!m_lamps.empty()) {
		std::string lit;
		int on = 0;
		for (const auto &e : m_lamps) {
			const lamp &l = e.second;
			if (l.level <= 0) continue;
			on++;
			char b[80];
			std::snprintf(b, sizeof(b), " %s=%d", l.name.c_str(), l.level);
			lit += b;
		}
		char head[96];
		std::snprintf(head, sizeof(head), " lamps: %zu driven, %d on:", m_lamps.size(), on);
		s += head + lit;
	}
	return s;
}

void spike3_outputs::sample(uint64_t now_ns, uint8_t *sol, size_t nsol, uint8_t *lamps, size_t nlamps) const
{
	m_now_ns = now_ns;
	// Mechanisms move and close their switches on every node poll tick too, before any output frame.
	toys_tick(now_ns);
	run_stepper_switches(now_ns);
	publish_mech_snapshot();
	m_dirty_lamps.clear();
	for (auto &item : m_coils) {
		const coil &c = item.second;
		if (!c.manual_id) continue;
		int level;
		if (c.servo) {
			level = coil_level_at(c, now_ns);
		} else {
			level = c.latched ? c.latch_level : now_ns < c.until_ns ? c.drive : now_ns < c.hold_until_ns ? c.hold_drive : c.held ? c.rule_hold_level : 0;
			if (c.slot >= 0) {
				const auto mit = m_masks.find(uint8_t(c.slot));
				if (mit != m_masks.end() && c.bit >= 0 && c.bit < 16 && (mit->second & (1u << c.bit))) level = 0;
			}
		}
		if (pokemon_servos && c.node == 10 && (c.bit == 6 || c.bit == 7)) {
			const size_t servo = 59 + c.bit;
			if (servo < nsol) sol[servo] = uint8_t(level > 255 ? 255 : level);
			continue;
		}
		const size_t id = c.manual_id <= 32 ? c.manual_id : c.manual_id + 18;
		const uint8_t value = uint8_t(level > 255 ? 255 : level);
		if (id < nsol) sol[id] = value;
		const size_t flip = c.name == "Left Flipper" ? 48 : c.name == "Right Flipper" ? 46 : 0;
		if (flip && flip < nsol) {
			sol[flip] = value;
			if (c.rule_primary >= 0 && c.rule_pulse_level) sol[33] = 255;
		}
	}
	if (lamps) for (auto &item : m_lamps) {
		const lamp &l = item.second;
		if (!l.manual_id || l.manual_id >= nlamps) continue;
		const uint8_t value = uint8_t(l.at(now_ns));
		lamps[l.manual_id] = value;
		if (value != l.published) {
			l.published = value;
			m_dirty_lamps.emplace_back(l.manual_id, value);
		}
	}
}

unsigned spike3_outputs::take_dirty_lamps(uint16_t *ids, uint8_t *values, unsigned capacity)
{
	const size_t count = std::min<size_t>(capacity, m_dirty_lamps.size());
	for (size_t i = 0; i < count; i++) {
		ids[i] = m_dirty_lamps[i].first;
		values[i] = m_dirty_lamps[i].second;
	}
	if (count) m_dirty_lamps.erase(m_dirty_lamps.begin(), m_dirty_lamps.begin() + std::ptrdiff_t(count));
	return unsigned(count);
}

std::vector<spike3_outputs::mech_entry> spike3_outputs::mech_list() const
{
	// Spike 2 mech_find order: for each group (machine boards slot < 12, then topper boards slot >= 12),
	// a board's motors/steppers by node with a node's motors before its steppers, then the toys that
	// group drives (coil/LED-line driven; channel toys are represented by their motor channel), then
	// that group's magnets. A topper hence never shifts a machine mech's number.
	std::vector<mech_entry> motors, steppers, magnets, toy_entries;
	auto add_motor = [&](int kind, uint8_t slot, uint16_t channel, uint32_t key) {
		for (const mech_entry &e : motors)
			if (e.slot == slot && e.channel == channel) return;
		mech_entry e;
		e.kind = kind;
		e.slot = slot;
		e.channel = channel;
		e.key = key;
		e.topper = slot >= 12;
		e.rank = 0;
		motors.push_back(e);
	};
	auto add_stepper = [&](uint8_t slot, uint16_t channel, uint32_t key) {
		for (const mech_entry &e : steppers)
			if (e.slot == slot && e.channel == channel) return;
		mech_entry e;
		e.kind = MECH_STEPPER;
		e.slot = slot;
		e.channel = channel;
		e.key = key;
		e.topper = slot >= 12;
		e.rank = 1;
		steppers.push_back(e);
	};
	auto add_magnet = [&](uint8_t slot, uint16_t channel, uint32_t key) {
		for (const mech_entry &e : magnets)
			if (e.slot == slot) return;
		mech_entry e;
		e.kind = MECH_MAGNET;
		e.slot = slot;
		e.channel = channel;
		e.key = key;
		e.topper = slot >= 12;
		e.rank = 3;
		magnets.push_back(e);
	};
	for (const mech_seed &seed : m_mech_seeds) {
		if (seed.kind == MECH_STEPPER) add_stepper(seed.slot, seed.channel, seed.key);
		else if (seed.kind == MECH_MAGNET) add_magnet(seed.slot, seed.channel, seed.key);
		else add_motor(seed.kind, seed.slot, seed.channel, seed.key);
	}
	for (const auto &e : m_motors) {
		const motor &m = e.second;
		if (m.slot < 0) continue;
		if (m.magnet) add_magnet(uint8_t(m.slot), uint16_t(m.channel), e.first);
		else add_motor(MECH_MOTOR, uint8_t(m.slot), uint16_t(m.channel), e.first);
	}
	for (const auto &e : m_steppers) {
		const stepper &st = e.second;
		if (st.slot < 0) continue;
		add_stepper(uint8_t(st.slot), uint16_t(st.channel), e.first);
	}
	for (size_t i = 0; i < m_toys.size(); i++) {
		const toy &t = m_toys[i];
		if (t.drive == TOY_CHANNEL) continue;
		mech_entry e;
		e.kind = MECH_TOY;
		e.slot = t.out_node;
		e.channel = uint16_t(i);
		e.key = UINT32_MAX;
		e.toy_index = int(i);
		e.topper = t.out_node >= 12;
		e.rank = 2;
		toy_entries.push_back(e);
	}
	auto by_slot_channel = [](const mech_entry &a, const mech_entry &b) {
		if (a.slot != b.slot) return a.slot < b.slot;
		if (a.channel != b.channel) return a.channel < b.channel;
		if (a.kind != b.kind) return a.kind < b.kind;
		return a.key < b.key;
	};
	std::sort(motors.begin(), motors.end(), by_slot_channel);
	std::sort(steppers.begin(), steppers.end(), by_slot_channel);
	std::sort(magnets.begin(), magnets.end(), by_slot_channel);
	std::sort(toy_entries.begin(), toy_entries.end(), [](const mech_entry &a, const mech_entry &b) {
		return a.toy_index < b.toy_index;
	});
	std::vector<mech_entry> list;
	for (const bool topper : { false, true }) {
		const auto here = [topper](uint8_t slot) { return (slot >= 12) == topper; };
		std::vector<mech_entry> gm, gs;
		for (const mech_entry &e : motors) if (here(e.slot)) gm.push_back(e);
		for (const mech_entry &e : steppers) if (here(e.slot)) gs.push_back(e);
		size_t mi = 0, si = 0;
		while (mi < gm.size() || si < gs.size()) {
			const bool motor_next = mi < gm.size() && (si >= gs.size() || gm[mi].slot <= gs[si].slot);
			if (motor_next) list.push_back(gm[mi++]);
			else list.push_back(gs[si++]);
		}
		for (const mech_entry &e : toy_entries) if (here(e.slot)) list.push_back(e);
		for (const mech_entry &e : magnets) if (here(e.slot)) list.push_back(e);
	}
	return list;
}

int spike3_outputs::mech_value(const mech_entry &e) const
{
	const uint64_t now = m_now_ns;
	auto toy_place = [](const toy &t) {
		return int(t.loop ? int(std::lround(t.x * 360.0)) % 360 : int(std::lround(t.x * 1000.0)));
	};
	if (e.kind == MECH_TOY) {
		if (e.toy_index < 0 || size_t(e.toy_index) >= m_toys.size()) return 0;
		return toy_place(m_toys[size_t(e.toy_index)]);
	}
	if (e.kind == MECH_MAGNET) {
		const motor *magnet = nullptr;
		const auto it = m_motors.find(e.key);
		if (it != m_motors.end() && it->second.magnet) magnet = &it->second;
		if (!magnet)
			for (const auto &me : m_motors)
				if (me.second.magnet && me.second.slot == int(e.slot)) { magnet = &me.second; break; }
		if (magnet) {
			const int mode = magnet->magnet_mode;
			return mode == 0 ? 0 : mode >= 3 ? 2 : 1;
		}
		const auto ci = m_coils.find(int(e.key));
		if (ci != m_coils.end()) return coil_level_at(ci->second, now) ? 1 : 0;
		return 0;
	}
	if (e.kind == MECH_STEPPER) {
		const auto it = m_steppers.find(e.key);
		if (it == m_steppers.end()) return 0;
		const stepper &st = it->second;
		const int32_t at = stepper_position(st, now);
		if (st.pinnode) return int(std::clamp(at, -32768, 32767));
		if (st.turning) return int(((at % STEPS_PER_TURN) + STEPS_PER_TURN) % STEPS_PER_TURN);
		return int(at);
	}
	const auto mi = m_motors.find(e.key);
	if (mi != m_motors.end()) {
		const motor &m = mi->second;
		if (m.pair) return m.position;
		if (m.toy >= 0 && size_t(m.toy) < m_toys.size()) return toy_place(m_toys[size_t(m.toy)]);
		if (m.magnet) return m.magnet_mode == 0 ? 0 : m.magnet_mode >= 3 ? 2 : 1;
		return motor_drive_at(m, now);
	}
	const auto ci = m_coils.find(int(e.key));
	if (ci != m_coils.end()) {
		const coil &c = ci->second;
		if (e.kind == MECH_SERVO) {
			if (c.servo && c.servo_active) return c.servo_target;
			const auto st = m_strobes.find(e.slot);
			if (st != m_strobes.end() && st->second.second > now) return st->second.first;
			return 0;
		}
		return coil_level_at(c, now);
	}
	if (e.kind == MECH_SERVO) {
		const auto st = m_strobes.find(e.slot);
		if (st != m_strobes.end() && st->second.second > now) return st->second.first;
	}
	return 0;
}

void spike3_outputs::publish_mech_snapshot() const
{
	std::vector<int> values;
	const std::vector<mech_entry> list = mech_list();
	values.reserve(list.size());
	for (const mech_entry &e : list) values.push_back(mech_value(e));
	std::lock_guard<std::mutex> lock(m_snapshot_mutex);
	m_mech_snapshot.swap(values);
}

int spike3_outputs::mech(int mech_no) const
{
	if (mech_no < 0) return 0;
	std::lock_guard<std::mutex> lock(m_snapshot_mutex);
	if (size_t(mech_no) >= m_mech_snapshot.size()) return 0;
	return m_mech_snapshot[size_t(mech_no)];
}

int spike3_outputs::mech_count() const
{
	std::lock_guard<std::mutex> lock(m_snapshot_mutex);
	return int(m_mech_snapshot.size());
}
