// license:BSD-3-Clause

// PinMAME Spike 3 subsystem - the node boards' coil commands decoded to the game's own devices. See
// spike3_outputs.h

#include "spike3_outputs.h"

#include <algorithm>
#include <cstddef>
#include <cstdio>

namespace {

// The pin nodes' lamp grammar, as Kiki's nodebus_lamp_command.c implements the LPC1313 parser: 96
// channels (12 groups of 8), and the 1.43 image is the strict embedded-mode one
struct lamp_ev { uint16_t channel = 0; uint8_t level = 0, time = 0; };
constexpr unsigned PIN_CHANNELS = 96;
constexpr unsigned WIDE_CHANNELS = 512;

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
		if (d.node < 256 && d.bit < 256) m_driver_lookup[(uint32_t(d.node) << 8) | d.bit] = int32_t(i);
	}
	for (size_t i = 0; i < inv.lamps.size(); i++) {
		const auto &d = inv.lamps[i];
		if (d.node >= 0 && d.node < 32 && d.bit >= 0 && d.bit < int(WIDE_CHANNELS))
			m_lamp_lookup[(uint32_t(d.node) * WIDE_CHANNELS) | uint32_t(d.bit)] = int32_t(i);
	}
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
		if (!c.fires && !c.stops && !c.rules && !c.cleared) {
			c.manual_id = d.manual_id;
			c.node = d.node;
			c.bit = d.bit;
			c.name = d.name;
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

void spike3_outputs::frame(const spike3_inventory &inv, uint8_t slot, const uint8_t *inner, size_t len, uint64_t now_ns)
{
	if (len < 2) return;
	const uint8_t cmd = inner[0];
	const uint64_t payload_len = len - 2; // without the command and the checksum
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
	case 0x4d: // CoilStop: the driver's release
		if (payload_len >= 1) {
			coil &c = coil_for(inv, slot, inner[1], now_ns);
			c.stops++;
			c.drive = 0;
			c.hold_until_ns = 0;
			c.held = false;
			c.latched = false;
			c.latch_level = 0;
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
			c.hold_until_ns = 0;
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
}

void spike3_outputs::apply_leds(const spike3_inventory &inv, uint8_t slot, uint8_t cmd, const uint8_t *payload,
	size_t length, uint64_t now_ns, unsigned channels)
{
	std::vector<lamp_ev> events;
	bool parsed = false;
	if (cmd >= 0x80 && cmd <= 0xbf) parsed = parse_multiple2(cmd, payload, length, channels, events);
	else if (cmd >= 0xc0 && cmd <= 0xcf) parsed = parse_contiguous(payload, length, channels, events);
	else return;
	if (!parsed) {
		m_bad_led++;
		return;
	}
	for (const lamp_ev &e : events) {
		lamp &l = lamp_for(inv, slot, e.channel, now_ns);
		if (l.node < 0) continue;
		l.level = e.level;
		l.time = e.time;
		l.updates++;
	}
}

void spike3_outputs::wide_frame(const spike3_inventory &inv, uint8_t slot, const uint8_t *inner, size_t len, uint64_t now_ns)
{
	if (len < 2) return;
	const uint8_t cmd = inner[0];
	m_counts[(uint32_t(cmd) << 8) | slot]++;
	apply_leds(inv, slot, cmd, inner + 1, len - 2, now_ns, WIDE_CHANNELS);
}

// The node's local reflex (Kiki's nodebus_output.c reflex_primary_active / reflex_secondary_reached):
// a coil whose rule names this switch as its primary contact, with the switch reaching the rule's
// closed polarity, fires the rule's pulse; the end-of-stroke contact reaching it releases the hold
void spike3_outputs::switch_changed(const spike3_inventory &inv, uint8_t slot, uint8_t bit, bool closed, uint64_t now_ns)
{
	(void)inv;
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
	m_dirty_lamps.clear();
	for (auto &item : m_coils) {
		const coil &c = item.second;
		if (!c.manual_id) continue;
		if (pokemon_servos && c.node == 10 && (c.bit == 6 || c.bit == 7)) {
			const size_t servo = 59 + c.bit;
			if (servo < nsol) sol[servo] = uint8_t(c.drive);
			continue;
		}
		const size_t id = c.manual_id <= 32 ? c.manual_id : c.manual_id + 18;
		const int level = c.latched ? c.latch_level : now_ns < c.until_ns ? c.drive : now_ns < c.hold_until_ns ? c.hold_drive : c.held ? c.rule_hold_level : 0;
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
