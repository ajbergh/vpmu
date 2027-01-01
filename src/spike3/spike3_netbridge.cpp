// license:BSD-3-Clause

// PinMAME Spike 3 subsystem - the netbridge on /dev/ttyAMA5: framing and the bridge's own commands.
// See spike3_devices.h. The node boards behind it (command 0x41) are in spike3_nodes.cpp.
//
// The frame is STX cmd id payload checksum ETX; 0x02, 0x03 and 0x1b inside it travel as 0x1b followed by
// the byte with bit 7 set, and the checksum makes cmd + id + payload + checksum zero (mod 256). The
// replies the game's start-up needs follow what the Kiki project documents of the same firmware
// (docs/platforms/spike2-spike3/protocol.md there, checked against netbridge.elf's own code).

#include "spike3_devices.h"

#include <algorithm>
#include <cstdio>
#include <cstring>

namespace {
constexpr uint8_t STX = 0x02, ETX = 0x03, ESC = 0x1b;

std::string hex_text(const uint8_t *p, size_t n, size_t limit = 24)
{
	std::string s;
	char b[4];
	for (size_t i = 0; i < n && i < limit; i++) { std::snprintf(b, sizeof(b), "%02x", p[i]); s += b; }
	if (n > limit) s += "...";
	return s;
}
}

uint8_t spike3_machine::checksum(const uint8_t *p, size_t n)
{
	uint32_t sum = 0;
	for (size_t i = 0; i < n; i++) sum += p[i];
	return uint8_t(0u - sum);
}

// Bytes the game wrote: frames are taken out of them as their ETX arrives
void spike3_machine::bridge_write(const uint8_t *src, uint64_t len, uint64_t now_ns)
{
	for (uint64_t i = 0; i < len; i++) {
		const uint8_t b = src[i];
		if (b == STX) { m_rx.assign(1, STX); continue; }
		if (m_rx.empty()) continue;
		if (b != ETX) { if (m_rx.size() < 4096) m_rx.push_back(b); continue; }
		std::vector<uint8_t> logical(1, STX);
		bool escaped = false;
		for (size_t k = 1; k < m_rx.size(); k++) {
			if (m_rx[k] == ESC && !escaped) { escaped = true; continue; }
			logical.push_back(escaped ? uint8_t(m_rx[k] & 0x7f) : m_rx[k]);
			escaped = false;
		}
		logical.push_back(ETX);
		m_rx.clear();
		frame(logical, now_ns);
	}
}

void spike3_machine::reply(uint8_t cmd, uint8_t id, const std::vector<uint8_t> &payload)
{
	std::vector<uint8_t> logical = { STX, cmd, id };
	logical.insert(logical.end(), payload.begin(), payload.end());
	logical.push_back(checksum(logical.data() + 1, logical.size() - 1));
	m_tx.push_back(STX);
	for (size_t i = 1; i < logical.size(); i++) {
		const uint8_t b = logical[i];
		if (b == STX || b == ETX || b == ESC) { m_tx.push_back(ESC); m_tx.push_back(uint8_t(b | 0x80)); }
		else m_tx.push_back(b);
	}
	m_tx.push_back(ETX);
}

// The bridge announces itself when the game opens the port: its firmware version, with ID 0
void spike3_machine::announce()
{
	if (m_netbridge_version[1] == 98 && m_netbridge_version[2] >= 6) reply(0x20, 0, { 0, 0, 98, m_netbridge_version[2], 0xff });
}

void spike3_machine::frame(const std::vector<uint8_t> &f, uint64_t now_ns)
{
	if (f.size() < 5) return;
	const uint8_t cmd = f[1], id = f[2];
	const size_t payload = f.size() - 5;
	m_cmd_counts[uint32_t(cmd) << 8]++;
	if (checksum(f.data() + 1, f.size() - 2) != 0) {
		if (first_time("bad checksum")) log("bridge: a frame with a bad checksum: " + hex_text(f.data(), f.size()));
		return;
	}
	const uint8_t *data = f.data() + 3;
	// bridge firmware 0.98.6 and later answer the version and the CRC requests as separate commands
	const bool split = m_netbridge_version[0] == 0 && m_netbridge_version[1] == 98 && m_netbridge_version[2] >= 6;
	switch (cmd) {
	case 0x30: // the bridge firmware's CRC-32
		reply(split ? 0x30 : 0x20, id, { uint8_t(m_netbridge_crc), uint8_t(m_netbridge_crc >> 8), uint8_t(m_netbridge_crc >> 16), uint8_t(m_netbridge_crc >> 24) });
		return;
	case 0x20: // the bridge's version
		if (split) reply(0x20, id, { 0, 0, 98, m_netbridge_version[2], 0xff });
		else reply(0x10, id, { 0, 0, 0, 0 });
		return;
	case 0x10: // the power board's boot and runtime versions
		reply(0x10, id, { m_powerdist_version[0], m_powerdist_version[1], m_powerdist_version[2], m_powerdist_version[0], m_powerdist_version[1], m_powerdist_version[2], 0 });
		return;
	case 0x15: reply(0x15, id, { 0xff }); return;     // power status
	case 0x12: reply(0x12, id, { 60 }); return;       // the line frequency
	case 0x18: // the power board's image: subcommand 0x17 asks for its checksum, length and whether it is valid
		if (payload > 0 && data[0] == 0x17) reply(0x18, id, m_powerdist_known ? std::vector<uint8_t>{ 0xc6, 0x2b, 0x7c, 0x2d, 1 } : std::vector<uint8_t>(5, 0));
		else reply(0x18, id, { 0 });
		return;
	case 0x19: reply(0x19, id, { 120, 0 }); return;   // the line voltage
	case 0x1c: case 0x11: reply(cmd, id, {}); return; // acknowledged
	case 0x16: reply(0x16, id, { 0x01, 0x00, 0x02, 0x00 }); return; // the power board has booted
	case 0x1d: reply(0x1d, id, { 0xff, 0xff, 0xff, 0xff }); return;
	case 0x21: // the backbox's brightness: percent, fade time, frequency
		if (payload == 3 || payload == 5) m_backbox_percent = data[0];
		if (id) reply(0x21, id, { m_backbox_percent });
		return;
	case 0x27: // the backbox LCD: its status poll alternates 0x06 and 0x02; the backlight's setters have no reply
		if (payload && (data[0] == 4 || data[0] == 5)) return;
		m_cmd27++;
		reply(0x27, id, { uint8_t((m_cmd27 & 1) ? 0x06 : 0x02) });
		return;
	case 0x25: { // node enumeration: the next populated slot that is not blocked, 0 after one sweep
		uint8_t next = 0;
		for (int step = 1; step < 32; step++) {
			const uint8_t s = uint8_t((m_enum_cursor + step - 1) % 31 + 1);
			if (!board_at(s) || m_blocked.count(s)) continue;
			if (s > m_enum_cursor) { m_enum_cursor = s; next = s; }
			break;
		}
		if (!next) m_enum_cursor = 0;
		reply(0x25, id, { next });
		return;
	}
	case 0x29: // WS2812_SetNumLEDs: channel 0..3, then a count (3 bytes) or four part lengths (9)
		if (payload == 3 || payload == 9) {
			const unsigned channel = data[0];
			const std::string key = "ws2812-" + std::to_string(channel);
			if (first_time(key)) {
				char text[128];
				if (payload == 3)
					std::snprintf(text, sizeof(text), "bridge: WS2812 channel %u: %u LEDs",
						channel, unsigned(data[1] | (unsigned(data[2]) << 8)));
				else
					std::snprintf(text, sizeof(text), "bridge: WS2812 channel %u: parts %u+%u+%u+%u",
						channel, unsigned(data[1] | (unsigned(data[2]) << 8)),
						unsigned(data[3] | (unsigned(data[4]) << 8)),
						unsigned(data[5] | (unsigned(data[6]) << 8)),
						unsigned(data[7] | (unsigned(data[8]) << 8)));
				log(text);
			}
		}
		return;
	case 0x2f: { // WS2812_NodeSetLED: [channel] [n] [node lamp frame's cmd + body] [pad]
		if (payload < 3) return;
		const unsigned channel = data[0], n = data[1];
		if (n < 1 || payload < size_t(n) + 2) return;
		// The bridge's strip connectors: channel 0 speakers (node 7), channel 1 topper (node 14),
		// channel 2 cabinet strips (node 2), as the rig's s3bridge maps every title.
		static const uint8_t slots[4] = { 7, 14, 2, 0 };
		const uint8_t slot = channel < 4 ? slots[channel] : 0;
		if (!slot || !m_inventory.found) return;
		std::vector<uint8_t> inner(data + 2, data + 2 + n);
		inner.push_back(0); // the node frame's checksum is not carried by the bridge command
		m_outputs.wide_frame(m_inventory, slot, inner.data(), inner.size(), now_ns);
		return;
	}
	case 0x2a: case 0x2b: case 0x2c: return; // the other LED strip commands: no reply
	case 0x40:
		if (first_time("cmd40")) log("bridge: cmd 0x40 (" + hex_text(f.data(), f.size()) + "), no reply");
		return;
	case 0x41: node_frame(f, now_ns); return;
	default:
		if (first_time("cmd" + std::to_string(cmd))) log("bridge: no reply to command " + hex_text(&cmd, 1) + " (" + hex_text(f.data(), f.size()) + ")");
		return;
	}
}
