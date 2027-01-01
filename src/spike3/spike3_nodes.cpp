// license:BSD-3-Clause

// PinMAME Spike 3 subsystem - the node boards behind the netbridge (its command 0x41). See spike3_devices.h
//
// The game's request is [slot | 0x80 | 0x40 if scrambled][inner length][inner command and its bytes, the
// last the game's checksum][how many reply bytes it wants]. The inner bytes go through a per-slot XOR
// stream once a key is fetched (all zero until then, so a first request is the same bytes either way).
// A reply is the inner bytes the board gives, the checksum that makes them zero, and a status byte whose
// bits 2 and 3 must be clear.

#include "spike3_devices.h"
#include "spike3_profiles.h"

#include <algorithm>
#include <cstdio>
#include <cstring>

void spike3_machine::cipher(const uint8_t key[16], uint8_t slot, uint8_t len, uint8_t *buf)
{
	const uint8_t mask = uint8_t(((slot & 0x1f) << 4) | (len & 0x0f));
	for (int i = 0; i < len; i++) buf[i] ^= uint8_t(key[i & 0x0f] ^ ((i & 1) ? uint8_t(~mask) : mask));
}

const spike3_machine::board *spike3_machine::board_at(uint8_t slot) const
{
	for (const board &b : m_cfg.boards) if (b.slot == slot) return &b;
	return nullptr;
}

namespace {

bool read_u32(spike3_memory &mem, uint64_t va, uint32_t &out) { return mem.get(va, out); }
bool read_u64(spike3_memory &mem, uint64_t va, uint64_t &out) { return mem.get(va, out); }
bool read_bytes(spike3_memory &mem, uint64_t va, uint8_t *dst, size_t n) { return mem.read(va, dst, n); }

// The version fields of one loaded firmware record, as Kiki's spike3_node_channel.c reads them from
// the profile's declared layout. r is {v1, v2, v3, v0}: GetVersion's major, minor, patch and family.
bool record_version(spike3_memory &mem, const spike3_profiles::nodebus_profile &nb, uint64_t cur,
	std::array<uint8_t, 4> &r)
{
	if (nb.image_header) {
		uint32_t valid = 0, size = 0, load = 0;
		uint64_t buffer = 0, simple = 0;
		if (!read_u32(mem, cur + 0x38u, valid) || valid != 1 ||
			!read_u32(mem, cur + 0x40u, size) || !read_u32(mem, cur + 0x3cu, load) ||
			!read_u64(mem, cur + 0x20u, buffer) || !buffer ||
			!read_u64(mem, cur + 0x28u, simple) ||
			size > 16u * 1024u * 1024u || buffer > UINT64_MAX - size) return false;
		bool got = false;
		if (size >= 0x2cu) {
			uint32_t start = 0, adjustment = 0, length = 0;
			if (read_u32(mem, buffer + 0x20u, start) && read_u32(mem, buffer + 0x24u, adjustment) &&
				read_u32(mem, buffer + 0x28u, length)) {
				uint32_t offset = uint32_t(start + length - adjustment - load);
				if (!(offset & 3u) && offset <= size - 4u) {
					for (;;) {
						uint32_t magic = 0;
						if (!read_u32(mem, buffer + offset, magic)) break;
						if (magic == 0xd31b4ac8u) {
							uint8_t version[3];
							if (size - offset >= 15u && read_bytes(mem, buffer + offset + 12u, version, sizeof(version))) {
								r = { version[0], version[1], version[2], 0 };
								got = true;
							}
							break;
						}
						if (!offset) break;
						offset -= 4u;
					}
				}
			}
		}
		if (!got && simple) {
			uint8_t version[11];
			if (read_bytes(mem, cur + 0x14u, version, sizeof(version))) {
				r = { version[0], version[2], version[4], version[10] };
				got = true;
			}
		}
		if (!got && size >= 12u) {
			uint8_t version[4];
			if (read_bytes(mem, buffer + 8u, version, sizeof(version))) {
				r = { version[1], version[2], version[3], version[0] }; // v0=version[0] .. v3=version[3]
				got = true;
			}
		}
		return got;
	}
	// LEGACY: simple record (+0x14, 11 bytes), else buffer+offset tail (+8, 4 bytes: v0,v1,v2,v3)
	uint64_t simple = 0;
	if (!read_u64(mem, cur + 0x28u, simple)) return false;
	if (simple) {
		uint8_t version[11];
		if (!read_bytes(mem, cur + 0x14u, version, sizeof(version))) return false;
		r = { version[0], version[2], version[4], version[10] };
		return true;
	}
	uint64_t buffer = 0;
	uint32_t offset = 0;
	if (!read_u64(mem, cur + 0x20u, buffer) || !buffer || !read_u32(mem, cur + 0x3cu, offset)) return false;
	uint8_t tail[4];
	if (!read_bytes(mem, buffer + uint64_t(offset) + 8u, tail, sizeof(tail))) return false;
	r = { tail[1], tail[2], tail[3], tail[0] };
	return true;
}

// Kiki's nodebus_version_for_slot record walk: node record key1, chip vtable key2, firmware list
bool runtime_firmware_version(spike3_memory &mem, const spike3_machine::board &b,
	const spike3_profiles::nodebus_profile &nb, std::array<uint8_t, 4> &r)
{
	if (!nb.node_record_base || !nb.node_record_stride || !nb.firmware_list_head || !nb.chip_vtable) return false;
	const uint64_t base = spike3_memory::PROGRAM_BASE;
	uint32_t key1 = 0;
	if (!read_u32(mem, base + nb.node_record_base + uint64_t(b.slot) * nb.node_record_stride + 0x60u, key1) || !key1)
		return false;
	uint32_t key2 = 0;
	bool chip_found = false;
	for (uint32_t i = 0; i < nb.chip_vtable_count; i++) {
		const uint64_t entry = base + nb.chip_vtable + uint64_t(i) * nb.chip_vtable_stride;
		uint32_t chip = 0;
		if (!read_u32(mem, entry + nb.chip_id_off, chip)) break;
		if (chip != b.chip) continue;
		if (read_u32(mem, entry + nb.chip_key2_off, key2)) chip_found = true;
		break;
	}
	uint64_t head = 0;
	if (!chip_found || !read_u64(mem, base + nb.firmware_list_head, head) || !head) return false;
	uint64_t cur = head;
	for (int guard = 0; cur && guard < 4096; guard++) {
		uint32_t rk1 = 0, rk2 = 0;
		if (!read_u32(mem, cur, rk1) || !read_u32(mem, cur + 4u, rk2)) return false;
		if (rk1 == key1 && rk2 == key2) return record_version(mem, nb, cur, r);
		uint64_t next = 0;
		if (!read_u64(mem, cur + 0x50u, next)) return false;
		cur = next;
	}
	return false;
}

} // anonymous namespace

// A board's firmware version. Kiki's nodebus_version_for_slot walks the game's own loaded firmware
// record using the profile's node-record anchors and layout (IMAGE_HEADER or LEGACY); when that
// does not answer, the .hex image's own header is read, then the profile's static firmware_v1/v2/v3/v0.
bool spike3_machine::version_of(const board &b, uint8_t v[4])
{
	const auto cached = m_versions.find(b.slot);
	if (cached != m_versions.end()) { std::memcpy(v, cached->second.data(), 4); return true; }
	const spike3_profiles::nodebus_profile *nb = spike3_profiles::nodebus_for_set(m_cfg.folder, m_cfg.version);
	auto remember = [&](const std::array<uint8_t, 4> &r, const std::string &how) {
		m_versions[b.slot] = r;
		std::memcpy(v, r.data(), 4);
		log("bridge: slot " + std::to_string(b.slot) + " " + how + ", version " + std::to_string(r[0]) + "." +
			std::to_string(r[1]) + "." + std::to_string(r[2]));
		return true;
	};
	if (nb) {
		std::array<uint8_t, 4> r = {};
		if (runtime_firmware_version(m_mem, b, *nb, r)) return remember(r, "firmware record");
	}
	const std::vector<std::string> files = m_cfg.list_game_files ? m_cfg.list_game_files() : std::vector<std::string>();
	const std::string prefix = b.firmware + "-" + b.chip_token + "-";
	for (const std::string &f : files) {
		if (f.compare(0, prefix.size(), prefix) != 0 || f.size() < 4 || f.compare(f.size() - 4, 4, ".hex") != 0) continue;
		std::vector<uint8_t> text;
		if (!m_cfg.read_file || !m_cfg.read_file(f, text)) continue;
		const auto nibble = [](uint8_t c) { return c <= '9' ? c - '0' : (c | 0x20) - 'a' + 10; };
		for (size_t i = 0; i + 9 + 32 <= text.size(); i++) {
			if (text[i] != ':' || text[i + 1] != '1' || text[i + 2] != '0' || text[i + 7] != '0' || text[i + 8] != '6') continue;
			uint8_t o[16];
			for (int k = 0; k < 16; k++) o[k] = uint8_t(nibble(text[i + 9 + 2 * k]) << 4 | nibble(text[i + 10 + 2 * k]));
			// +4 major, +6 minor, +8 patch unscrambled; +14, which passes as it is, the board family id GetVersion ends with
			const std::array<uint8_t, 4> r = { uint8_t(o[4] ^ o[0] ^ o[1]), uint8_t(o[6] ^ o[2] ^ o[3]), uint8_t(o[8] ^ o[5] ^ o[7]), o[14] };
			m_versions[b.slot] = r;
			std::memcpy(v, r.data(), 4);
			log("bridge: slot " + std::to_string(b.slot) + " runs " + f + ", version " + std::to_string(r[0]) + "." + std::to_string(r[1]) + "." + std::to_string(r[2]));
			return true;
		}
	}
	if (nb) {
		const std::array<uint8_t, 4> r = { nb->firmware_version[0], nb->firmware_version[1],
			nb->firmware_version[2], nb->firmware_version[3] };
		return remember(r, "profile static fallback");
	}
	return false;
}

// What the bridge frames when its block read of a node's reply times out: the bytes unread (0x55) and
// status bit 2
void spike3_machine::node_timeout(uint8_t id, uint8_t hint)
{
	if (hint < 2) return;
	std::vector<uint8_t> p(hint, 0x55);
	p[hint - 1] = 0x04;
	reply(0x41, id, p);
}

// A node's reply: the inner bytes end with their own checksum and the status byte
void spike3_machine::node_reply(uint8_t id, std::vector<uint8_t> inner)
{
	if (inner.size() >= 2) inner[inner.size() - 2] = checksum(inner.data(), inner.size() - 2);
	reply(0x41, id, inner);
}

void spike3_machine::node_frame(const std::vector<uint8_t> &f, uint64_t now_ns)
{
	const uint8_t id = f[2];
	const uint8_t *payload = f.data() + 3;
	const int payload_len = int(f.size()) - 5;
	if (payload_len < 3) return;
	const uint8_t slot_byte = payload[0], slot = slot_byte & 0x1f, inner_len = payload[1];
	if (2 + int(inner_len) > payload_len || !inner_len) {
		if (first_time("node-badframe-" + std::to_string(payload_len) + "-" + std::to_string(payload[0]) + "-" + std::to_string(payload[1]))) {
			char text[220];
			int n = std::snprintf(text, sizeof(text), "node: a 0x41 frame of %d payload bytes that is not [slot][len][inner]:", payload_len);
			for (int i = 0; i < payload_len && i < 30 && n < int(sizeof(text)) - 4; i++) n += std::snprintf(text + n, sizeof(text) - size_t(n), " %02x", payload[i]);
			log(text);
		}
		return;
	}
	uint8_t inner[256];
	std::memcpy(inner, payload + 2, inner_len);
	if (slot_byte & 0x40) cipher(m_keys[slot], slot, inner_len, inner);
	const uint8_t cmd = inner[0];
	const int hint_at = 2 + int(inner_len);
	const bool has_hint = hint_at < payload_len;
	const uint8_t hint = has_hint ? payload[hint_at] : 0;
	m_cmd_counts[(uint32_t(0x41) << 8) | cmd]++;
	// the board's outputs (coils, rules, lamps, servos, motors, steppers, toy drives) are the
	// machine's to decode to its own devices
	if (cmd == 0x40 || cmd == 0x41 || cmd == 0x4d || cmd == 0x42 || cmd == 0x45 || cmd == 0x46 || cmd == 0x50 ||
		(cmd >= 0x31 && cmd <= 0x34) || (cmd >= 0x51 && cmd <= 0x58) || cmd == 0x5b ||
		(cmd >= 0x80 && cmd <= 0xcf)) m_outputs.frame(m_inventory, slot, inner, inner_len, now_ns);
	const board *b = board_at(slot);
	if (first_time("node-seen-" + std::to_string(slot) + "-" + std::to_string(cmd) + "-" + std::to_string(inner_len) + "-" + std::to_string(hint))) {
		char text[160];
		int n = std::snprintf(text, sizeof(text), "node: slot %u%s inner 0x%02x len %u, %u reply bytes wanted:", unsigned(slot), b ? "" : " (no board)", unsigned(cmd), unsigned(inner_len), unsigned(has_hint ? hint : 0));
		for (int i = 1; i < inner_len && i < 12 && n < int(sizeof(text)) - 4; i++) n += std::snprintf(text + n, sizeof(text) - size_t(n), " %02x", inner[i]);
		log(text);
	}

	// A board counts the frames addressed to it, the GetStatus itself among them; GetStatus (0xff) gives the count
	// since the last one and clears it (the game compares it with its own count of what it sent the slot), and a
	// reset (0xf1) starts it over
	if (b) m_node_frames[slot]++;
	if (cmd == 0xf1) m_node_frames[slot] = 0;

	if (cmd == 0xf0 && inner_len >= 2) { // traffic: which slots the enumeration still yields
		switch (inner[1]) {
		case 0x10: m_blocked.erase(slot); break;
		case 0x11: m_blocked.clear(); m_enum_cursor = 0; break;
		case 0x20: m_blocked.insert(slot); break;
		default: break;
		}
		return;
	}
	if (!has_hint || hint < 2 || hint > 64) return; // a command with no reply wanted
	if (!b) { // no board there: a node that does not answer
		node_timeout(id, hint);
		return;
	}
	std::vector<uint8_t> out(hint, 0);
	switch (cmd) {
	case 0xfe: { // GetVersion: [0][v1 v2 v3][chip, 4][clock, 2][v0]
		uint8_t v[4] = { 1, 33, 0, 0 };
		version_of(*b, v);
		if (hint >= 10) {
			out[0] = slot; // [address | boot << 7]: the board runs its application
			out[1] = v[0]; out[2] = v[1]; out[3] = v[2];
			out[4] = uint8_t(b->chip); out[5] = uint8_t(b->chip >> 8); out[6] = uint8_t(b->chip >> 16); out[7] = uint8_t(b->chip >> 24);
			if (hint >= 12) { out[8] = 0xe8; out[9] = 0x03; } // a board's ticks, 1000 a second
			if (hint >= 13) out[10] = v[3];
		}
		node_reply(id, out);
		return;
	}
	case 0x11: { // the switch poll: each input byte, rotated by the game's seed and XORed with the board's state
		const uint8_t x = inner_len == 3 ? inner[1] : 0;
		for (int i = 0; i < 8 && i < hint - 2; i++) {
			const unsigned r = unsigned(i) & 7u;
			out[size_t(i)] = uint8_t(((x << r) | (x >> ((8u - r) & 7u))) ^ m_inputs[slot][i]);
		}
		node_reply(id, out);
		return;
	}
	case 0xff: // GetStatus: [frames taken since the last GetStatus, u32][status bits, u32]
		if (hint >= 10) for (int i = 0; i < 4; i++) out[size_t(i)] = uint8_t(m_node_frames[slot] >> (8 * i));
		m_node_frames[slot] = 0;
		node_reply(id, out);
		return;
	case 0xf9: // key fetch: a checked block; a profile-verified QR reader page 0 reports its version
		if (b->qr && inner_len >= 3 && inner[1] == 0 && hint >= 8 &&
			spike3_profiles::qr_f9_identity_verified(m_cfg.folder, m_cfg.version)) {
			uint8_t v[4] = { 1, 33, 0, 0 };
			version_of(*b, v);
			out[4] = v[0]; out[5] = v[1];
		}
		node_reply(id, out);
		return;
	case 0xfa: case 0xfc: case 0xfd: case 0xf2: // probes and key fetches: a checked block
		node_reply(id, out);
		return;
	case 0x38: case 0x39: case 0x3a: case 0x3b: case 0x3c: case 0x3d: { // stepper status: [position s16][progress u16][flags]
		int position = 0;
		uint16_t progress = 0;
		uint8_t flags = 0;
		const uint8_t ch = uint8_t(cmd - 0x38);
		m_outputs.stepper_status(slot, ch, now_ns, position, progress, flags);
		if (hint >= 7) {
			out[0] = uint8_t(position); out[1] = uint8_t(position >> 8);
			out[2] = uint8_t(progress); out[3] = uint8_t(progress >> 8);
			out[4] = flags;
		}
		node_reply(id, out);
		return;
	}

	default:
		if (first_time("node-cmd-" + std::to_string(slot) + "-" + std::to_string(cmd))) {
			char text[96];
			std::snprintf(text, sizeof(text), "bridge: slot %u inner command 0x%02x (%u bytes, %u wanted) is not modelled: no reply", unsigned(slot), unsigned(cmd), unsigned(inner_len), unsigned(hint));
			log(text);
		}
		node_timeout(id, hint);
		return;
	}
}
