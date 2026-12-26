// license:BSD-3-Clause

// PinMAME Spike 3 subsystem - the game's device tables found by structure. See spike3_inventory.h

#include "spike3_inventory.h"
#include "spike3_memory.h"

#include <algorithm>
#include <map>
#include <set>

namespace {

// The master device table's record (AArch64)
constexpr uint64_t MASTER_STRIDE = 0x50;
constexpr size_t M_NS = 0x08, M_GROUP = 0x20, M_POS = 0x22, M_CLS = 0x24, M_TYP = 0x26;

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

int lamp_driver_node(int group)
{
	switch (group) {
	case 1: case 3: case 5: case 6: return 1; // cabinet / coin door
	case 7: return 8;
	case 8: return 9;
	case 9: return 10;
	case 10: return 11;
	default: return -1;
	}
}

int node_of(int cls, int group) { return cls == 1 ? switch_node(group) : lamp_driver_node(group); }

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
	bool cstr(uint64_t va, std::string &out) const { return va && mem.read_string(va, out, 128); }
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
	while (n < 8000 && r.name_at(va, proper, upper)) {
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

// The table with the longest run of records (every Spike 3 image has one)
bool find_master(const reader &r, uint64_t image_base, uint64_t image_end, master_table &out)
{
	uint32_t best = 0;
	for (uint64_t va = image_base; va + MASTER_STRIDE <= image_end; va += 8) {
		uint64_t namep = 0;
		if (!r.u64(va, namep) || !namep) continue;
		std::string s;
		if (!r.cstr(namep, s) || !is_printable_name(s)) continue;
		const uint32_t run = master_run(r, va);
		if (run < 64) continue;
		if (run > best) { best = run; out.base = va; }
		va += uint64_t(run) * MASTER_STRIDE - 8; // continue after the run
	}
	if (!best) return false;
	out.count = best;
	out.cls.resize(best);
	out.group.resize(best);
	out.pos.resize(best);
	out.type.resize(best);
	for (uint32_t i = 0; i < best; i++) {
		const uint64_t va = out.base + uint64_t(i) * MASTER_STRIDE;
		if (!r.u16(va + M_CLS, out.cls[i])) out.cls[i] = 0;
		if (!r.u16(va + M_GROUP, out.group[i])) out.group[i] = 0;
		if (!r.u16(va + M_POS, out.pos[i])) out.pos[i] = 0;
		if (!r.u16(va + M_TYP, out.type[i])) out.type[i] = 0;
	}
	return true;
}

} // anonymous namespace

namespace {

constexpr uint16_t CALLOUT_MAX = 1200; // cabinet callouts are 1000+N; above this a callout is garbage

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

// Scores a run of records as a class's object array: the longest stretch whose callouts look like
// callouts (a decorative bank with no physical board stays in), most records joining a class master
// record on a physical board, non-zero near-unique callouts
bool score_array(const master_table &m, int cls, const std::vector<uint16_t> &manual, const std::vector<uint16_t> &mi,
	std::vector<uint16_t> &manual_out, std::vector<uint16_t> &mi_out, size_t &trim_offset, int &distinct, int &on_node)
{
	const size_t n = mi.size();
	if (n < 5) return false;
	auto excluded = [&](uint16_t idx) { return idx < m.count && m.cls[idx] == cls && node_of(cls, m.group[idx]) < 0; };
	size_t best_i = 0, best_j = 0;
	for (size_t i = 0; i < n;) {
		if (manual[i] > CALLOUT_MAX && !excluded(mi[i])) { i++; continue; }
		size_t j = i + 1;
		while (j < n) {
			if (manual[j] > CALLOUT_MAX && !excluded(mi[j])) break;
			j++;
		}
		if (j - i > best_j - best_i) { best_i = i; best_j = j; }
		i = j;
	}
	if (best_j - best_i < 5) return false;
	int onn = 0, ratio_den = int(best_j - best_i), nz = 0;
	std::set<uint16_t> distinct_set, nz_set;
	for (size_t i = best_i; i < best_j; i++) {
		const uint16_t idx = mi[i];
		if (idx >= m.count || m.cls[idx] != cls) continue;
		if (node_of(cls, m.group[idx]) >= 0) {
			onn++;
			distinct_set.insert(idx);
			if (manual[i] > 0) { nz++; nz_set.insert(manual[i]); }
		} else {
			ratio_den--;
		}
	}
	if (onn < 5 || ratio_den <= 0 || double(onn) / double(ratio_den) < 0.55) return false;
	if (nz * 2 < onn) return false;
	if (!nz_set.empty() && double(nz_set.size()) < 0.7 * double(nz)) return false;
	manual_out.assign(manual.begin() + std::ptrdiff_t(best_i), manual.begin() + std::ptrdiff_t(best_j));
	mi_out.assign(mi.begin() + std::ptrdiff_t(best_i), mi.begin() + std::ptrdiff_t(best_j));
	trim_offset = best_i;
	distinct = int(distinct_set.size());
	on_node = onn;
	return true;
}

// The class's object array: the record-aligned run of its stride that joins the most distinct class
// records (every record whose master-index field holds a valid index of the class is a candidate
// start)
bool detect_class(const reader &r, spike3_memory &mem, const master_table &m, int cls, uint64_t image_base, uint64_t image_end, array_hit &best)
{
	const class_layout L = layout_of(cls);
	// Pages and offsets are already visited in ascending order. Reject runs shorter
	// than the five records required below before allocating any candidate storage.
	std::vector<uint64_t> starts;
	for (uint64_t page = image_base & ~(spike3_memory::PAGE_SIZE - 1); page < image_end; page += spike3_memory::PAGE_SIZE) {
		if (!mem.is_mapped(page)) continue;
		const uint8_t *hp = mem.host(page, spike3_memory::PAGE_SIZE, false);
		for (uint64_t o = 0; o + 2 <= spike3_memory::PAGE_SIZE; o += 2) {
			uint16_t idx = 0;
			if (hp) idx = uint16_t(hp[o] | (uint16_t(hp[o + 1]) << 8));
			else if (!mem.read(page + o, &idx, 2)) continue;
			if (!idx || idx >= m.count || m.cls[idx] != cls) continue;
			unsigned k = 1;
			for (; k < 5; k++) {
				if (!r.u16(page + o + k * L.stride, idx) || !idx || idx >= m.count || m.cls[idx] != cls) break;
			}
			if (k == 5) starts.push_back(page + o - L.mi_off);
		}
	}
	bool any = false;
	for (uint64_t s : starts) {
		std::vector<uint16_t> manual, mi;
		uint64_t p = s;
		for (;;) {
			uint16_t idx = 0, man = 0;
			if (!r.u16(p + L.mi_off, idx) || !idx || idx >= m.count || m.cls[idx] != cls) break;
			if (!r.u16(p + L.id_off, man)) man = 0;
			mi.push_back(idx);
			manual.push_back(man);
			p += L.stride;
		}
		if (mi.size() < 5) continue;
		array_hit hit;
		hit.stride = L.stride;
		hit.id_off = L.id_off;
		hit.mi_off = L.mi_off;
		size_t trim = 0;
		if (!score_array(m, cls, manual, mi, hit.manual, hit.master_index, trim, hit.distinct, hit.on_node)) continue;
		hit.base = s + uint64_t(trim) * L.stride;
		hit.records = int(hit.manual.size());
		if (!any || hit.better(best)) { best = std::move(hit); any = true; }
	}
	return any;
}

} // anonymous namespace

spike3_inventory spike3_find_inventory(spike3_memory &mem, uint64_t image_base, uint64_t image_end)
{
	spike3_inventory inv;
	reader r{ mem };
	master_table m;
	if (!find_master(r, image_base, image_end, m)) return inv;
	inv.found = true;
	inv.master_base = m.base;
	inv.master_count = m.count;
	// a switch's runtime number: its ordinal among the program's switches (1-based)
	std::vector<int> sw_ordinal(m.count, 0);
	int ord = 0;
	for (uint32_t i = 0; i < m.count; i++) if (m.cls[i] == 1) sw_ordinal[i] = ++ord;
	for (int cls = 3; cls >= 1; cls--) {
		array_hit hit;
		if (!detect_class(r, mem, m, cls, image_base, image_end, hit)) continue;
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
			row.node = node_of(cls, row.group);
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
