// license:BSD-3-Clause

// PinMAME Spike 3 subsystem - the node boards' coil commands decoded to the game's own devices. See
// spike3_outputs.h

#include "spike3_outputs.h"

#include <cstdio>

void spike3_outputs::start(std::function<void (const std::string &)> log)
{
	m_log = std::move(log);
	m_coils.clear();
	m_counts.clear();
	m_noted.clear();
}

spike3_outputs::coil &spike3_outputs::coil_for(const spike3_inventory &inv, uint8_t slot, uint8_t index, uint64_t now_ns)
{
	// the board's DR index is the inventory's driver row for that board and position
	for (const spike3_device_row &d : inv.drivers) {
		if (d.node == slot && d.bit == index) {
			coil &c = m_coils[d.manual_id];
			if (!c.fires && !c.stops && !c.rules && !c.cleared) {
				c.manual_id = d.manual_id;
				c.node = d.node;
				c.bit = d.bit;
				c.name = d.name;
			}
			c.last_ns = now_ns;
			return c;
		}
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
		if (payload_len >= 9) { // long form: kick PWM LE16, hold level, hold PWM LE16, duration LE16
			const int kick = int(inner[3]) | (int(inner[4]) << 8);
			const int hold = inner[5];
			const int hold_pwm = int(inner[6]) | (int(inner[7]) << 8);
			const int duration = int(inner[8]) | (int(inner[9]) << 8);
			c.level = kick ? kick : hold ? hold : hold_pwm;
			c.duration = duration;
		} else {
			c.level = -1; // the short form carries no level: a default pulse
			c.duration = 0;
		}
		c.fires++;
		break;
	}
	case 0x4d: // CoilStop: the driver's release
		if (payload_len >= 1) coil_for(inv, slot, inner[1], now_ns).stops++;
		break;
	case 0x41: { // CoilConfig: the driver's rule (armed, or cleared when only its index came)
		if (payload_len < 1) return;
		coil &c = coil_for(inv, slot, inner[1], now_ns);
		if (payload_len >= 2) c.rules++;
		else c.cleared++;
		break;
	}
	default:
		m_counts[(uint32_t(cmd) << 8) | slot]++;
		break;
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
		if (c.rules) m += " rules " + std::to_string(c.rules);
		if (c.cleared) m += " cleared " + std::to_string(c.cleared);
		char head[160];
		std::snprintf(head, sizeof(head), " %s (%d-DR-%d, manual %u)%s;", c.name.c_str(), c.node, c.bit, unsigned(c.manual_id), m.c_str());
		s += head;
	}
	if (!m_counts.empty()) {
		std::string lamps;
		for (const auto &e : m_counts) {
			char b[32];
			std::snprintf(b, sizeof(b), " %02x/slot%u x%llu", unsigned(e.first >> 8), unsigned(e.first & 0xff), (unsigned long long)e.second);
			lamps += b;
		}
		s += " lamp-write commands (not decoded to lamps yet):" + lamps;
	}
	return s;
}
