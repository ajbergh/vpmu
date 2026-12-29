// license:BSD-3-Clause

// PinMAME Spike 3 subsystem - the game's device tables found by structure. See spike3_inventory.h

#include "spike3_inventory.h"
#include "spike3_memory.h"
#include "spike3_profiles.h"

#include <algorithm>
#include <cstring>
#include <map>
#include <set>

namespace {

// The master device table's record (AArch64)
constexpr uint64_t MASTER_STRIDE = 0x50;
constexpr size_t M_NS = 0x08, M_GROUP = 0x20, M_POS = 0x22, M_CLS = 0x24, M_TYP = 0x26;
constexpr uint32_t MAX_MASTER_RECORDS = 8000; // master_run's record limit

struct class_layout { uint64_t stride; size_t id_off, mi_off; };
class_layout layout_of(int cls)
{
	switch (cls) {
	case 3: return { 0x28, 0x00, 0x02 }; // a lamp record: callout and master index at its head
	case 2: return { 0x58, 0x00, 0x02 }; // a driver record
	default: return { 0x40, 0x28, 0x2a }; // a switch record: five pointers first
	}
}

// Matrix group -> physical board (Spike 3; the same candidate maps Kiki's builder uses)
int switch_node(int group)
{
	static const int groups[] = { 5, 6, 7, 8, 9, 10 }, nodes[] = { 0, 1, 8, 9, 10, 11 };
	for (int i = 0; i < 6; i++) if (groups[i] == group) return nodes[i];
	return -1;
}

int lamp_driver_node(int group, const std::string &folder, const std::string &version)
{
	// The device table's group is the board's 1-based place in the title's node directory. The
	// directory's order is fixed by the hardware slots: node 2 (cabinet strips), 4 (QR), 7 (speaker
	// strips), 14 (topper strips), 0 (CPU), 1 (cabinet), 8/9/10 (playfield), 12/13 (topper).
	int node;
	switch (group) {
	case 1: node = 2; break;   // cabinet light strips (ws2812node)
	case 2: node = 4; break;   // QR reader
	case 3: node = 7; break;   // backbox speaker lights (ws2812node)
	case 4: node = 14; break;  // bridge-attached topper LEDs
	case 5: node = 0; break;   // CPU board's own lights
	case 6: node = 1; break;   // cabinet / coin door
	case 7: node = 8; break;
	case 8: node = 9; break;
	case 9: node = 10; break;
	case 10: node = 12; break;
	case 11: node = 13; break;
	default: return -1;
	}
	return spike3_profiles::topper_group_node(folder, version, group, node);
}

int node_of(int cls, int group, const std::string &folder, const std::string &version)
{
	return cls == 1 ? switch_node(group) : lamp_driver_node(group, folder, version);
}

// Device names are UTF-8 (typographic apostrophes in some titles); control bytes are not names
bool is_printable_name(const std::string &s)
{
	if (s.empty() || s.size() > 127) return false;
	bool letter = false;
	for (unsigned char c : s) {
		if (c < 0x20 || c == 0x7f) return false;
		if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z')) letter = true;
	}
	if (!letter) return false;
	for (size_t i = 0; i < s.size(); i++) {
		const unsigned char c = uint8_t(s[i]);
		if (c < 0x80) continue;
		const int n = c >= 0xf0 ? 3 : c >= 0xe0 ? 2 : c >= 0xc0 ? 1 : -1;
		if (n < 0 || i + size_t(n) >= s.size()) return false;
		for (int k = 1; k <= n; k++) if ((uint8_t(s[i + size_t(k)]) & 0xc0) != 0x80) return false;
		i += size_t(n);
	}
	return true;
}

struct reader
{
	spike3_memory &mem;
	bool u16(uint64_t va, uint16_t &v) const { return mem.get(va, v); }
	bool u64(uint64_t va, uint64_t &v) const { return mem.get(va, v); }
	// A page at a time rather than one host() per byte: the device names are scanned at startup
	bool cstr(uint64_t va, std::string &out) const
	{
		out.clear();
		if (!va) return false;
		uint64_t at = va;
		while (out.size() < 128) {
			const uint64_t off = at & (spike3_memory::PAGE_SIZE - 1);
			const size_t n = size_t(std::min<uint64_t>(128 - out.size(), spike3_memory::PAGE_SIZE - off));
			const uint8_t *p = mem.host(at, n, false);
			if (!p) {
				std::string rest;
				if (!mem.read_string(at, rest, 128 - out.size())) return false;
				out += rest;
				return true;
			}
			const uint8_t *z = static_cast<const uint8_t *>(std::memchr(p, 0, n));
			if (z) {
				out.append(reinterpret_cast<const char *>(p), size_t(z - p));
				return true;
			}
			out.append(reinterpret_cast<const char *>(p), n);
			at += n;
		}
		return true;
	}
	// a name through a pointer: the string at `va` itself, and the proper-case name through the
	// record's name-structure pointer
	bool name_at(uint64_t va, std::string &proper, std::string &upper) const
	{
		uint64_t namep = 0;
		if (!u64(va, namep) || !namep || !cstr(namep, upper) || !is_printable_name(upper)) return false;
		uint64_t ns = 0, properp = 0;
		if (!u64(va + M_NS, ns) || !ns || !u64(ns, properp) || !cstr(properp, proper) || !is_printable_name(proper)) return false;
		return true;
	}
};

// How many master records run from `va`: each a printable name pair, a class 0..3 (the table starts
// with a class-0 "INVALID" record, and object records index the table from that one) and a matrix
// group 0..32
uint32_t master_run(const reader &r, uint64_t va)
{
	uint32_t n = 0;
	std::string proper, upper;
	while (n < MAX_MASTER_RECORDS && r.name_at(va, proper, upper)) {
		uint16_t cls = 99, group = 0xffff;
		if (!r.u16(va + M_CLS, cls) || cls > 3) break;
		if (!r.u16(va + M_GROUP, group) || group > 32) break;
		n++;
		va += MASTER_STRIDE;
	}
	return n;
}

struct master_table
{
	uint64_t base = 0;
	uint32_t count = 0;
	std::vector<uint16_t> cls;
	std::vector<uint16_t> group, pos, type;
};

} // anonymous namespace

namespace {

constexpr uint16_t CALLOUT_MAX = 4096; // cabinet strips 1500+N and speaker rings 1000+N; above this a callout is garbage

struct array_hit
{
	uint64_t base = 0, stride = 0;
	size_t id_off = 0, mi_off = 0;
	std::vector<uint16_t> manual, master_index;
	int distinct = 0, on_node = 0, records = 0;
	bool better(const array_hit &o) const
	{
		if (distinct != o.distinct) return distinct > o.distinct;
		if (on_node != o.on_node) return on_node > o.on_node;
		return records > o.records;
	}
};

// Score all suffixes of a run in a single reverse pass. A repeated pattern
// in Pokemon LE 0.87.0 looks like thousands of device records. Rewalking
// from each candidate used to take over 30 seconds before the first poll.
void score_run(const master_table &m, int cls, const class_layout &layout, uint64_t start,
	const std::vector<uint16_t> &manual, const std::vector<uint16_t> &mi, array_hit &best,
	const std::string &folder, const std::string &version)
{
	std::set<uint16_t> distinct, callouts;
	int on_node = 0, nonzero = 0;
	size_t end = mi.size(), first = end, last = end;
	for (size_t i = end; i-- > 0;) {
		if (node_of(cls, m.group[mi[i]], folder, version) >= 0) {
			if (manual[i] > CALLOUT_MAX) {
				end = i;
				distinct.clear();
				callouts.clear();
				on_node = nonzero = 0;
				continue;
			}
			on_node++;
			distinct.insert(mi[i]);
			if (manual[i]) { nonzero++; callouts.insert(manual[i]); }
		}
		if (on_node < 5 || nonzero * 2 < on_node || callouts.size() * 10 < size_t(nonzero) * 7) continue;
		array_hit hit;
		hit.distinct = int(distinct.size());
		hit.on_node = on_node;
		hit.records = int(end - i);
		hit.base = start + i * layout.stride;
		if (!hit.better(best) && (best.better(hit) || hit.base >= best.base)) continue;
		hit.stride = layout.stride;
		hit.id_off = layout.id_off;
		hit.mi_off = layout.mi_off;
		best = std::move(hit);
		first = i;
		last = end;
	}
	if (first < last) {
		best.manual.assign(manual.begin() + first, manual.begin() + last);
		best.master_index.assign(mi.begin() + first, mi.begin() + last);
	}
}

// The class's object array: the record-aligned runs whose master-index fields all hold valid
// class records, scored for the best join to distinct master records. `starts` is the raw
// candidate list collected during the image scan, in ascending order.
bool detect_class(const reader &r, const master_table &m, int cls, const std::vector<uint64_t> &starts,
	array_hit &best, const std::string &folder, const std::string &version)
{
	const class_layout L = layout_of(cls);
	std::vector<uint64_t> scanned(L.stride);
	for (uint64_t s : starts) {
		const uint64_t p0 = s + L.mi_off;
		uint16_t idx = 0;
		if (!r.u16(p0, idx) || !idx || idx >= m.count || m.cls[idx] != cls) continue;
		unsigned k = 1;
		for (; k < 5; k++) {
			if (!r.u16(p0 + uint64_t(k) * L.stride, idx) || !idx || idx >= m.count || m.cls[idx] != cls) break;
		}
		if (k != 5) continue;
		auto &until = scanned[s % L.stride];
		if (s < until) continue;
		std::vector<uint16_t> manual, mi;
		uint64_t p = s;
		for (;;) {
			uint16_t midx = 0, man = 0;
			if (!r.u16(p + L.mi_off, midx) || !midx || midx >= m.count || m.cls[midx] != cls) break;
			if (!r.u16(p + L.id_off, man)) man = 0;
			mi.push_back(midx);
			manual.push_back(man);
			p += L.stride;
		}
		until = p;
		score_run(m, cls, L, s, manual, mi, best, folder, version);
	}
	return best.records != 0;
}

} // anonymous namespace

spike3_inventory spike3_find_inventory(spike3_memory &mem, uint64_t image_base, uint64_t image_end,
	const std::string &folder, const std::string &version)
{
	spike3_inventory inv;
	reader r{ mem };
	master_table m;
	std::vector<uint64_t> raw_starts[4];
	const class_layout layouts[4] = { layout_of(1), layout_of(1), layout_of(2), layout_of(3) };

	// One pass over the image pages finds the master table and collects candidate class-array
	// starts for all three classes. Candidates are a superset (nonzero master indices below the
	// record limit) filtered against the found master classes below, preserving the same order and
	// scoring as the former per-class scans.
	const uint64_t page_begin = image_base & ~(spike3_memory::PAGE_SIZE - 1);
	uint64_t master_skip_until = 0;
	for (uint64_t page = page_begin; page < image_end; page += spike3_memory::PAGE_SIZE) {
		if (!mem.is_mapped(page)) continue;
		const uint8_t *hp = mem.host(page, spike3_memory::PAGE_SIZE, false);
		auto read16 = [&](uint64_t addr) -> uint16_t {
			if (hp && addr >= page && addr + 2 <= page + spike3_memory::PAGE_SIZE) {
				const size_t off = size_t(addr - page);
				return uint16_t(hp[off] | (uint16_t(hp[off + 1]) << 8));
			}
			uint16_t v = 0;
			r.u16(addr, v);
			return v;
		};
		// master table candidates are 8-byte aligned from image_base
		for (uint64_t o = (image_base & 7); o + 8 <= spike3_memory::PAGE_SIZE; o += 8) {
			const uint64_t va = page + o;
			if (va < image_base) continue;
			if (va + MASTER_STRIDE > image_end) break;
			if (va < master_skip_until) continue;
			uint64_t namep = 0;
			if (hp) std::memcpy(&namep, hp + o, sizeof(namep));
			else if (!r.u64(va, namep)) continue;
			if (!namep || namep >= spike3_memory::SPACE || !mem.is_mapped(namep)) continue;
			std::string s;
			if (!r.cstr(namep, s) || !is_printable_name(s)) continue;
			const uint32_t run = master_run(r, va);
			if (run < 64) continue;
			if (run > m.count) { m.count = run; m.base = va; }
			master_skip_until = va + uint64_t(run) * MASTER_STRIDE;
		}
		for (uint64_t o = 0; o + 2 <= spike3_memory::PAGE_SIZE; o += 2) {
			const uint64_t va = page + o;
			const uint16_t idx = hp ? uint16_t(hp[o] | (uint16_t(hp[o + 1]) << 8)) : read16(va);
			if (!idx || idx >= MAX_MASTER_RECORDS) continue;
			for (int cls = 1; cls <= 3; cls++) {
				const class_layout &L = layouts[cls];
				bool ok = true;
				for (unsigned k = 1; k < 5; k++) {
					const uint16_t v = read16(va + uint64_t(k) * L.stride);
					if (!v || v >= MAX_MASTER_RECORDS) { ok = false; break; }
				}
				if (ok) raw_starts[cls].push_back(va - L.mi_off);
			}
		}
	}
	if (!m.count) return inv;

	const uint32_t best = m.count;
	m.cls.resize(best);
	m.group.resize(best);
	m.pos.resize(best);
	m.type.resize(best);
	for (uint32_t i = 0; i < best; i++) {
		const uint64_t va = m.base + uint64_t(i) * MASTER_STRIDE;
		if (!r.u16(va + M_CLS, m.cls[i])) m.cls[i] = 0;
		if (!r.u16(va + M_GROUP, m.group[i])) m.group[i] = 0;
		if (!r.u16(va + M_POS, m.pos[i])) m.pos[i] = 0;
		if (!r.u16(va + M_TYP, m.type[i])) m.type[i] = 0;
	}

	inv.found = true;
	inv.master_base = m.base;
	inv.master_count = m.count;
	// a switch's runtime number: its ordinal among the program's switches (1-based)
	std::vector<int> sw_ordinal(m.count, 0);
	int ord = 0;
	for (uint32_t i = 0; i < m.count; i++) if (m.cls[i] == 1) sw_ordinal[i] = ++ord;
	for (int cls = 3; cls >= 1; cls--) {
		array_hit hit;
		if (!detect_class(r, m, cls, raw_starts[cls], hit, folder, version)) continue;
		inv.class_base[cls] = hit.base;
		inv.class_count[cls] = hit.manual.size();
		for (size_t k = 0; k < hit.manual.size(); k++) {
			const uint16_t idx = hit.master_index[k];
			spike3_device_row row;
			row.kind = cls;
			row.manual_id = hit.manual[k];
			row.master_index = idx;
			row.group = m.group[idx];
			row.pos = m.pos[idx];
			row.type = m.type[idx];
			row.node = node_of(cls, row.group, folder, version);
			row.bit = row.pos; // a switch's position is its input number K; a lamp/driver's is its place
			row.sw_id = cls == 1 ? sw_ordinal[idx] : 0;
			r.name_at(m.base + uint64_t(idx) * MASTER_STRIDE, row.name, row.upper);
			if (row.node < 0) continue; // a bank the game has no physical board for (QR reader status, ...
			                            // decorative lamp banks): the builder's rows leave it out too
			(cls == 1 ? inv.switches : cls == 2 ? inv.drivers : inv.lamps).push_back(std::move(row));
		}
	}
	return inv;
}

const spike3_device_row *spike3_inventory::find_switch(uint16_t manual_id) const
{
	for (const spike3_device_row &d : switches) if (d.manual_id == manual_id) return &d;
	return nullptr;
}
