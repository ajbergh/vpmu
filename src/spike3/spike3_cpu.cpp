// license:BSD-3-Clause

// PinMAME Spike 3 subsystem - the game CPU on dynarmic's A64 frontend. See spike3_cpu.h

#include "spike3_cpu.h"

#include "dynarmic/interface/A64/a64.h"
#include "dynarmic/interface/A64/config.h"
#include "dynarmic/interface/exclusive_monitor.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace {
std::string hex(uint64_t v) { char b[24]; std::snprintf(b, sizeof(b), "0x%09llx", (unsigned long long)v); return b; }
}

// Memory, SVC, exceptions and time, as dynarmic asks for them. The page table serves every access
// to a committed page; these are the rest: lazy pages not touched yet, accesses across pages, and
// faults
class spike3_cpu::callbacks final : public Dynarmic::A64::UserCallbacks
{
public:
	explicit callbacks(spike3_cpu &cpu) : m_cpu(cpu) {}

	template <typename T> T load(uint64_t vaddr)
	{
		T v{};
		if (!m_cpu.m_mem.read(vaddr, &v, sizeof(T))) m_cpu.fault("read from unmapped " + hex(vaddr) + " at pc " + hex(m_cpu.pc()));
		return v;
	}
	template <typename T> void store(uint64_t vaddr, T v)
	{
		if (!m_cpu.m_mem.write(vaddr, &v, sizeof(T))) m_cpu.fault("write to unmapped " + hex(vaddr) + " at pc " + hex(m_cpu.pc()));
	}
	template <typename T> bool store_exclusive(uint64_t vaddr, T v, T expected)
	{
		uint8_t *p = m_cpu.m_mem.host(vaddr, sizeof(T));
		if (!p) { m_cpu.fault("exclusive write to unmapped " + hex(vaddr)); return false; }
		T cur;
		std::memcpy(&cur, p, sizeof(T));
		if (std::memcmp(&cur, &expected, sizeof(T)) != 0) return false;
		std::memcpy(p, &v, sizeof(T));
		return true;
	}

	std::optional<std::uint32_t> MemoryReadCode(Dynarmic::A64::VAddr vaddr) override
	{
		uint32_t v;
		if (!m_cpu.m_mem.read(vaddr, &v, 4)) return std::nullopt;
		return v;
	}
	std::uint8_t MemoryRead8(Dynarmic::A64::VAddr a) override { return load<uint8_t>(a); }
	std::uint16_t MemoryRead16(Dynarmic::A64::VAddr a) override { return load<uint16_t>(a); }
	std::uint32_t MemoryRead32(Dynarmic::A64::VAddr a) override { return load<uint32_t>(a); }
	std::uint64_t MemoryRead64(Dynarmic::A64::VAddr a) override { return load<uint64_t>(a); }
	Dynarmic::A64::Vector MemoryRead128(Dynarmic::A64::VAddr a) override { return load<Dynarmic::A64::Vector>(a); }
	void MemoryWrite8(Dynarmic::A64::VAddr a, std::uint8_t v) override { store(a, v); }
	void MemoryWrite16(Dynarmic::A64::VAddr a, std::uint16_t v) override { store(a, v); }
	void MemoryWrite32(Dynarmic::A64::VAddr a, std::uint32_t v) override { store(a, v); }
	void MemoryWrite64(Dynarmic::A64::VAddr a, std::uint64_t v) override { store(a, v); }
	void MemoryWrite128(Dynarmic::A64::VAddr a, Dynarmic::A64::Vector v) override { store(a, v); }
	bool MemoryWriteExclusive8(Dynarmic::A64::VAddr a, std::uint8_t v, std::uint8_t e) override { return store_exclusive(a, v, e); }
	bool MemoryWriteExclusive16(Dynarmic::A64::VAddr a, std::uint16_t v, std::uint16_t e) override { return store_exclusive(a, v, e); }
	bool MemoryWriteExclusive32(Dynarmic::A64::VAddr a, std::uint32_t v, std::uint32_t e) override { return store_exclusive(a, v, e); }
	bool MemoryWriteExclusive64(Dynarmic::A64::VAddr a, std::uint64_t v, std::uint64_t e) override { return store_exclusive(a, v, e); }
	bool MemoryWriteExclusive128(Dynarmic::A64::VAddr a, Dynarmic::A64::Vector v, Dynarmic::A64::Vector e) override { return store_exclusive(a, v, e); }

	void InterpreterFallback(Dynarmic::A64::VAddr pc, size_t n) override
	{
		uint32_t word = 0;
		m_cpu.m_mem.read(pc, &word, 4);
		m_cpu.fault("no translation for " + std::to_string(n) + " instruction(s) at " + hex(pc) + " (first word " + hex(word) + ")");
	}

	void CallSVC(std::uint32_t swi) override
	{
		if (m_cpu.m_svc) m_cpu.m_svc(swi);
	}

	void ExceptionRaised(Dynarmic::A64::VAddr pc, Dynarmic::A64::Exception e) override
	{
		using E = Dynarmic::A64::Exception;
		switch (e) {
		case E::SendEvent: case E::SendEventLocal:
			return;
		// a spinning thread: give the CPU to the next one
		case E::Yield: case E::WaitForEvent: case E::WaitForInterrupt:
			m_cpu.end_slice();
			return;
		case E::UnallocatedEncoding: case E::ReservedValue: case E::UnpredictableInstruction: {
			uint32_t word = 0;
			m_cpu.m_mem.read(pc, &word, 4);
			m_cpu.fault("undefined instruction " + hex(word) + " at " + hex(pc));
			return;
		}
		case E::Breakpoint: m_cpu.fault("breakpoint (brk) at " + hex(pc)); return;
		default: m_cpu.fault("CPU exception " + std::to_string(int(e)) + " at " + hex(pc)); return;
		}
	}

	void AddTicks(std::uint64_t ticks) override { m_cpu.m_ticks_used += int64_t(ticks); }
	std::uint64_t GetTicksRemaining() override
	{
		const int64_t left = m_cpu.m_ticks_budget - m_cpu.m_ticks_used;
		return left > 0 ? uint64_t(left) : 0;
	}
	std::uint64_t GetCNTPCT() override { return m_cpu.m_counter ? m_cpu.m_counter() : 0; }

private:
	spike3_cpu &m_cpu;
};

struct spike3_cpu::jit_holder
{
	Dynarmic::ExclusiveMonitor monitor{ 1 };
	std::unique_ptr<Dynarmic::A64::Jit> jit;

	// Translating ahead (see spike3_cpu.h): the blocks known from earlier runs and this one, the ones still to
	// translate, and where the passes over those stand
	struct warm_entry { uint64_t desc; uint32_t len; uint32_t sum; };
	bool warm_on = false;
	std::vector<warm_entry> warm_all;             // every block known: the list given at the start, then this run's new ones
	std::vector<std::vector<uint8_t>> warm_ir;    // parallel to warm_all: saved optimized IR for restoration
	std::vector<uint8_t> warm_compiled;           // parallel to warm_all: compiled this run already
	size_t warm_given = 0;                        // how many of them came with the list
	std::unordered_map<uint64_t, size_t> warm_index; // descriptor -> entry in warm_all
	std::vector<warm_entry> warm_pending;         // from the list, not translated yet
	size_t warm_pos = 0, warm_kept = 0;
	int warm_pass = 0;
	uint64_t warm_next_ms = 0, warm_done = 0;
	bool warm_inside = false;
	uint64_t resident = 0, deferred = 0, capacity_stops = 0;
	// Opt-in diagnostics (VPMU_JIT_STATS=<file>)
	std::string stats_path, dump_path;
	std::vector<uint64_t> warm_made_desc;
	uint64_t set_blocks_us = 0, warm_calls = 0, warm_wall_us = 0, warm_validate_us = 0, warm_precompile_us = 0, warm_precompile_calls = 0;
	uint64_t warm_restored = 0, warm_ir_fallback = 0, warm_ir_loaded_blocks = 0, warm_ir_loaded_bytes = 0, warm_ir_stored = 0;
	uint64_t warm_restore_us = 0;
	uint64_t observed_demand_blocks = 0, observed_demand_ns = 0, observed_warm_blocks = 0, observed_warm_ns = 0;
};

// The A64 backend's translate-ahead hooks are x64 only (src/spike2/dynarmic/0005-x64-a64-translate-ahead.patch)
#if defined(_M_X64) || defined(__x86_64__)
#define SPIKE3_JITWARM 1
#endif

namespace {
// A block's checksum: its descriptor (where it starts and the FPCR state it was translated for) and its guest
// code, so an entry changed in any way (a damaged file) matches nothing and is never translated
uint32_t warm_sum(uint64_t desc, const uint8_t *p, size_t n)
{
	uint32_t h = 2166136261u;
	for (int i = 0; i < 8; i++, desc >>= 8) h = (h ^ uint8_t(desc)) * 16777619u;
	while (n--) h = (h ^ *p++) * 16777619u;
	return h;
}
// The list as it is kept between runs: this header, then count entries (jit_holder::warm_entry, 16 bytes each).
// format is dynarmic's number for its descriptors' layout: a list from a build with another layout is not used
struct warm_header { char magic[8]; uint32_t version; uint32_t count; uint64_t format; };
constexpr char WARM_MAGIC[8] = { 'S', '3', 'B', 'L', 'O', 'C', 'K', 'S' };
constexpr uint32_t WARM_VERSION = 1;
constexpr size_t WARM_MAX = 4000000;      // blocks kept at most (64 MB)
constexpr uint32_t WARM_MAX_LEN = 4096;   // a block's guest code, in bytes, at most
constexpr int WARM_PASSES = 40;           // passes over the list before what still matches nothing is left alone
constexpr uint64_t WARM_PC_MASK = (uint64_t(1) << 56) - 1; // the A64 location descriptor's PC field

// Optional section appended to the .jit list: saved optimized IR per block, for PrecompileIR restoration.
// Older/smaller list-only files still load and fall back to descriptor Precompile.
struct ir_section_header { char magic[8]; uint32_t version; uint32_t count; uint64_t format; };
struct ir_section_entry { uint64_t desc; uint32_t len; uint32_t sum; };
constexpr char IR_SECTION_MAGIC[8] = { 'S', '3', 'I', 'R', 'B', 'L', 'O', 'B' };
constexpr uint32_t IR_SECTION_VERSION = 1;
uint32_t bytes_sum(const uint8_t *p, size_t n)
{
	uint32_t h = 2166136261u;
	while (n--) h = (h ^ *p++) * 16777619u;
	return h;
}
}

spike3_cpu::spike3_cpu(spike3_memory &mem)
	: m_mem(mem)
	, m_cb(std::make_unique<callbacks>(*this))
	, m_jit(std::make_unique<jit_holder>())
{
	Dynarmic::A64::UserConfig conf;
	conf.callbacks = m_cb.get();
	conf.processor_id = 0;
	conf.global_monitor = &m_jit->monitor;
	conf.tpidr_el0 = &m_tpidr;
	conf.tpidrro_el0 = &m_tpidrro;
	conf.cntfrq_el0 = COUNTER_HZ;
	// Cortex-A72: 64-byte cache lines (CTR_EL0 as the kernel shows it to user mode), DC ZVA on 64 bytes
	conf.ctr_el0 = 0x8444c004;
	conf.dczid_el0 = 4;
	conf.page_table = mem.page_table();
	conf.page_table_address_space_bits = spike3_memory::SPACE_BITS;
	conf.silently_mirror_page_table = false;
	conf.enable_cycle_counting = true;
	m_jit->jit = std::make_unique<Dynarmic::A64::Jit>(conf);
#ifdef SPIKE3_JITWARM
	{
		// On by default on Windows, where it has been tried: VPMU_JITWARM=0 in the environment turns it off there, and
		// VPMU_JITWARM=1 on elsewhere (when it is off nothing is recorded either)
		const char *env = std::getenv("VPMU_JITWARM");
		jit_holder &h = *m_jit;
		if (const char *dump = std::getenv("VPMU_JIT_DUMP"); dump && *dump) h.dump_path = dump;
		if (const char *stats = std::getenv("VPMU_JIT_STATS"); stats && *stats) {
			h.stats_path = stats;
			h.jit->ObserveTranslations([&h](uint64_t, uint64_t ns, size_t, size_t) {
				if (h.warm_inside) { ++h.observed_warm_blocks; h.observed_warm_ns += ns; }
				else { ++h.observed_demand_blocks; h.observed_demand_ns += ns; }
			});
		}
#ifdef _WIN32
		h.warm_on = !(env && env[0] == '0');
#else
		h.warm_on = env && env[0] == '1';
#endif
		if (h.warm_on) h.jit->SetCompileHook([this](uint64_t desc, uint64_t pc, uint64_t end_pc) {
			jit_holder &h = *m_jit;
			if (h.warm_inside || end_pc <= pc) return;
			const uint64_t len = end_pc - pc;
			uint8_t code[WARM_MAX_LEN];
			if (len > sizeof(code) || !m_mem.read(pc, code, size_t(len))) return;
			const jit_holder::warm_entry e{ desc, uint32_t(len), warm_sum(desc, code, size_t(len)) };
			const auto known = h.warm_index.find(desc);
			if (known != h.warm_index.end()) {
				// The guest code at this descriptor changed since the saved list was made: replace the stale
				// checksum; warm() reads the current entry from warm_all through warm_index.
				h.warm_all[known->second] = e;
				h.warm_compiled[known->second] = 1;
				return;
			}
			if (h.warm_all.size() >= WARM_MAX) return;
			h.warm_index.emplace(desc, h.warm_all.size());
			h.warm_all.push_back(e);
			h.warm_ir.emplace_back();
			h.warm_compiled.push_back(1);
		});
		h.jit->SetIRStoreHook([this](uint64_t desc, const uint8_t *data, size_t size) {
			jit_holder &h = *m_jit;
			if (!h.warm_on || !data || !size) return;
			const auto it = h.warm_index.find(desc);
			if (it == h.warm_index.end() || it->second >= h.warm_ir.size()) return;
			h.warm_ir[it->second].assign(data, data + size);
			++h.warm_ir_stored;
		});
	}
#endif
	spike3_memory::install_host_fault_handler(); // POSIX: ahead of dynarmic's, which the JIT has installed now
}

size_t spike3_cpu::set_blocks(const uint8_t *data, size_t size)
{
#ifdef SPIKE3_JITWARM
	jit_holder &h = *m_jit;
	const auto set_begin = std::chrono::steady_clock::now();
	warm_header head;
	if (!h.warm_on || !data || size < sizeof(head)) return 0;
	std::memcpy(&head, data, sizeof(head));
	if (std::memcmp(head.magic, WARM_MAGIC, sizeof(head.magic)) || head.version != WARM_VERSION ||
	    head.format != Dynarmic::A64::Jit::DescriptorFormat()) {
		if (m_note) m_note("cpu: the list of blocks from earlier runs is not for this build; a new one is made");
		return 0;
	}
	const size_t count = std::min<size_t>({ head.count, (size - sizeof(head)) / sizeof(jit_holder::warm_entry), WARM_MAX });
	for (size_t i = 0; i < count; i++) {
		jit_holder::warm_entry e;
		std::memcpy(&e, data + sizeof(head) + i * sizeof(e), sizeof(e));
		if (e.len && e.len <= WARM_MAX_LEN && (e.desc & 3) == 0 && !h.warm_index.count(e.desc)) {
			h.warm_index.emplace(e.desc, h.warm_all.size());
			h.warm_all.push_back(e);
			h.warm_ir.emplace_back();
			h.warm_compiled.push_back(0);
		}
	}
	const size_t list_end = sizeof(head) + count * sizeof(jit_holder::warm_entry);
	if (size >= list_end + sizeof(ir_section_header)) {
		ir_section_header ih;
		std::memcpy(&ih, data + list_end, sizeof(ih));
		if (!std::memcmp(ih.magic, IR_SECTION_MAGIC, sizeof(ih.magic)) && ih.version == IR_SECTION_VERSION &&
		    ih.format == Dynarmic::A64::Jit::IRFormat()) {
			const size_t icount = std::min<size_t>({ ih.count, (size - list_end - sizeof(ih)) / sizeof(ir_section_entry), WARM_MAX });
			size_t blob_at = list_end + sizeof(ih) + icount * sizeof(ir_section_entry);
			for (size_t i = 0; i < icount; i++) {
				ir_section_entry ie;
				std::memcpy(&ie, data + list_end + sizeof(ih) + i * sizeof(ie), sizeof(ie));
				if (ie.len > size - blob_at) break;
				const uint8_t *blob = data + blob_at;
				blob_at += ie.len;
				if (bytes_sum(blob, ie.len) != ie.sum) continue;
				const auto it = h.warm_index.find(ie.desc);
				if (it == h.warm_index.end() || it->second >= h.warm_ir.size()) continue;
				h.warm_ir[it->second].assign(blob, blob + ie.len);
				++h.warm_ir_loaded_blocks;
				h.warm_ir_loaded_bytes += ie.len;
			}
		}
	}
	h.warm_given = h.warm_all.size();
	h.warm_pending = h.warm_all;
	if (h.warm_pending.empty()) h.warm_pass = 1; // an accepted empty list is already settled
	h.set_blocks_us += uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - set_begin).count());
	if (m_note) m_note("cpu: " + std::to_string(h.warm_given) + " blocks known from earlier runs will be translated ahead");
	return h.warm_given;
#else
	(void)data; (void)size;
	return 0;
#endif
}

bool spike3_cpu::warm_settled() const
{
#ifdef SPIKE3_JITWARM
	const jit_holder &h = *m_jit;
	// three passes over the list (what still matches nothing then is dropped), or the first one translated all of it
	return h.warm_pass >= 3 || (h.warm_pass >= 1 && h.warm_pending.empty());
#else
	return true;
#endif
}

std::vector<uint8_t> spike3_cpu::blocks() const
{
	std::vector<uint8_t> out;
#ifdef SPIKE3_JITWARM
	const jit_holder &h = *m_jit;
	// A block of the list that matched no code in three whole passes or more is dropped: the program is not what it was
	// (another build of the machine, say). One that is only loaded later in a game comes back the next time it runs
	std::unordered_set<uint64_t> stale;
	if (h.warm_pass >= 3) for (size_t i = 0; i < h.warm_pending.size(); i++)
		if (i < h.warm_kept || i >= h.warm_pos) stale.insert(h.warm_pending[i].desc); // between the two: this pass's, already looked at
	if (h.warm_all.size() == stale.size()) return out;
	warm_header head;
	std::memcpy(head.magic, WARM_MAGIC, sizeof(head.magic));
	head.version = WARM_VERSION;
	head.count = uint32_t(h.warm_all.size() - stale.size());
	head.format = Dynarmic::A64::Jit::DescriptorFormat();
	out.resize(sizeof(head) + size_t(head.count) * sizeof(jit_holder::warm_entry));
	std::memcpy(out.data(), &head, sizeof(head));
	size_t at = sizeof(head);
	size_t ir_count = 0, ir_bytes = 0;
	for (size_t i = 0; i < h.warm_all.size(); i++) {
		const auto &e = h.warm_all[i];
		if (stale.count(e.desc)) continue;
		std::memcpy(out.data() + at, &e, sizeof(e));
		at += sizeof(e);
		if (i < h.warm_ir.size() && !h.warm_ir[i].empty()) {
			++ir_count;
			ir_bytes += h.warm_ir[i].size();
		}
	}
	if (ir_count) {
		const size_t ir_at = out.size();
		out.resize(ir_at + sizeof(ir_section_header) + ir_count * sizeof(ir_section_entry) + ir_bytes);
		ir_section_header ih;
		std::memcpy(ih.magic, IR_SECTION_MAGIC, sizeof(ih.magic));
		ih.version = IR_SECTION_VERSION;
		ih.count = uint32_t(ir_count);
		ih.format = Dynarmic::A64::Jit::IRFormat();
		std::memcpy(out.data() + ir_at, &ih, sizeof(ih));
		size_t entry_at = ir_at + sizeof(ih), blob_at = entry_at + ir_count * sizeof(ir_section_entry);
		for (size_t i = 0; i < h.warm_all.size(); i++) {
			const auto &e = h.warm_all[i];
			if (stale.count(e.desc) || i >= h.warm_ir.size() || h.warm_ir[i].empty()) continue;
			const auto &blob = h.warm_ir[i];
			ir_section_entry ie{ e.desc, uint32_t(blob.size()), bytes_sum(blob.data(), blob.size()) };
			std::memcpy(out.data() + entry_at, &ie, sizeof(ie));
			entry_at += sizeof(ie);
			std::memcpy(out.data() + blob_at, blob.data(), blob.size());
			blob_at += blob.size();
		}
	}
#endif
	return out;
}

int spike3_cpu::warm(int budget_us, uint64_t guest_ms)
{
#ifdef SPIKE3_JITWARM
	jit_holder &h = *m_jit;
	if (budget_us <= 0 || h.warm_pass >= WARM_PASSES || h.warm_pos >= h.warm_pending.size() || guest_ms < h.warm_next_ms) return 0;
	const auto start = std::chrono::steady_clock::now();
	const auto deadline = start + std::chrono::microseconds(budget_us);
	int made = 0;
	uint8_t code[WARM_MAX_LEN];
	const bool timing = !h.stats_path.empty();
	++h.warm_calls;
	h.warm_inside = true;
	while (h.warm_pos < h.warm_pending.size()) {
		if (std::chrono::steady_clock::now() >= deadline) break;
		// Reserve the same headroom as Dynarmic Precompile. Keep the cursor
		// intact until a cache clear permits warmup again.
		if (h.jit->TranslationSpace() < 16 * 1024 * 1024) {
			++h.capacity_stops;
			h.warm_next_ms = guest_ms + 1000;
			break;
		}
		const jit_holder::warm_entry pending = h.warm_pending[h.warm_pos++];
		jit_holder::warm_entry e = pending;
		size_t entry_index = SIZE_MAX;
		if (const auto known = h.warm_index.find(e.desc); known != h.warm_index.end()) {
			entry_index = known->second;
			if (entry_index < h.warm_compiled.size() && h.warm_compiled[entry_index]) { ++h.resident; continue; }
			e = h.warm_all[entry_index];
		}
		const uint64_t pc = e.desc & WARM_PC_MASK;
		// only code that is there now and is what ran last time; the rest waits for a later pass
		const auto validate_begin = timing ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
		const bool valid = m_mem.read(pc, code, e.len) && warm_sum(e.desc, code, e.len) == e.sum;
		if (timing) h.warm_validate_us += uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - validate_begin).count());
		if (!valid) { ++h.deferred; h.warm_pending[h.warm_kept++] = e; continue; }
		const auto compile_begin = timing ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
		bool compiled = false;
		if (entry_index < h.warm_ir.size() && !h.warm_ir[entry_index].empty()) {
			const auto &blob = h.warm_ir[entry_index];
			compiled = h.jit->PrecompileIR(e.desc, blob.data(), blob.size());
			if (compiled) {
				++h.warm_restored;
				if (timing) h.warm_restore_us += uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - compile_begin).count());
			} else {
				++h.warm_ir_fallback;
			}
		}
		if (!compiled) compiled = h.jit->Precompile(e.desc);
		if (timing) {
			h.warm_precompile_us += uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - compile_begin).count());
			++h.warm_precompile_calls;
		}
		if (compiled) {
			made++;
			if (entry_index < h.warm_compiled.size()) h.warm_compiled[entry_index] = 1;
			if (!h.dump_path.empty()) h.warm_made_desc.push_back(e.desc);
		} else ++h.resident;
	}
	h.warm_inside = false;
	if (timing) h.warm_wall_us += uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - start).count());
	h.warm_done += uint64_t(made);
	if (h.warm_pos >= h.warm_pending.size()) {
		// end of a pass: what did not match stays for the next one, a few seconds on (a library not loaded yet)
		h.warm_pending.resize(h.warm_kept);
		h.warm_pos = h.warm_kept = 0;
		h.warm_pass++;
		h.warm_next_ms = guest_ms + 3000;
		if (h.warm_pass == 1 && m_note) m_note("cpu: " + std::to_string(h.warm_done) + " blocks translated ahead; " + std::to_string(h.warm_pending.size()) + " of the list match no code yet");
	}
	return made;
#else
	(void)budget_us; (void)guest_ms;
	return 0;
#endif
}

spike3_cpu::~spike3_cpu()
{
#ifdef SPIKE3_JITWARM
	const jit_holder &h = *m_jit;
	if (h.stats_path.empty()) return;
	if (FILE *out = std::fopen(h.stats_path.c_str(), "w")) {
		std::fprintf(out, "warm_on=%d\ngiven=%zu\nall=%zu\npasses=%d\nwarm_calls=%llu\n"
			"warm_wall_us=%llu\nwarm_validate_us=%llu\nwarm_precompile_us=%llu\nwarm_precompile_calls=%llu\n"
			"made=%llu\nresident=%llu\ndeferred=%llu\ncapacity_stops=%llu\nset_blocks_us=%llu\n"
			"demand_blocks=%llu\ndemand_ns=%llu\nwarm_blocks=%llu\nwarm_ns=%llu\n"
			"cache_clears=%llu\ncache_ranges=%llu\ntranslation_space=%zu\n"
			"warm_restored=%llu\nwarm_ir_fallback=%llu\nwarm_ir_loaded_blocks=%llu\nwarm_ir_loaded_bytes=%llu\nwarm_ir_stored=%llu\nwarm_restore_us=%llu\n",
			h.warm_on ? 1 : 0, h.warm_given, h.warm_all.size(), h.warm_pass,
			(unsigned long long)h.warm_calls, (unsigned long long)h.warm_wall_us,
			(unsigned long long)h.warm_validate_us, (unsigned long long)h.warm_precompile_us,
			(unsigned long long)h.warm_precompile_calls, (unsigned long long)h.warm_done,
			(unsigned long long)h.resident, (unsigned long long)h.deferred,
			(unsigned long long)h.capacity_stops, (unsigned long long)h.set_blocks_us,
			(unsigned long long)h.observed_demand_blocks, (unsigned long long)h.observed_demand_ns,
			(unsigned long long)h.observed_warm_blocks, (unsigned long long)h.observed_warm_ns,
			(unsigned long long)h.jit->WholeCacheClears(), (unsigned long long)h.jit->RangeInvalidations(),
			h.jit->TranslationSpace(), (unsigned long long)h.warm_restored,
			(unsigned long long)h.warm_ir_fallback, (unsigned long long)h.warm_ir_loaded_blocks,
			(unsigned long long)h.warm_ir_loaded_bytes, (unsigned long long)h.warm_ir_stored,
			(unsigned long long)h.warm_restore_us);
		std::fclose(out);
	}
	if (!h.dump_path.empty()) {
		if (FILE *out = std::fopen(h.dump_path.c_str(), "wb")) {
			const uint64_t count = h.warm_made_desc.size();
			std::fwrite(&count, sizeof(count), 1, out);
			if (count) std::fwrite(h.warm_made_desc.data(), sizeof(uint64_t), size_t(count), out);
			std::fclose(out);
		}
	}
#endif
}

void spike3_cpu::fault(const std::string &what)
{
	end_slice();
	if (m_fault) m_fault(what);
}

void spike3_cpu::save_context(context &ctx) const
{
	const auto &j = *m_jit->jit;
	const auto r = j.GetRegisters();
	std::memcpy(ctx.x, r.data(), sizeof(ctx.x));
	ctx.sp = j.GetSP();
	ctx.pc = j.GetPC();
	ctx.pstate = j.GetPstate();
	ctx.fpcr = j.GetFpcr();
	ctx.fpsr = j.GetFpsr();
	const auto v = j.GetVectors();
	std::memcpy(ctx.v.data(), v.data(), sizeof(ctx.v));
	ctx.tpidr = m_tpidr;
}

void spike3_cpu::load_context(const context &ctx)
{
	auto &j = *m_jit->jit;
	std::array<std::uint64_t, 31> r;
	std::memcpy(r.data(), ctx.x, sizeof(ctx.x));
	j.SetRegisters(r);
	j.SetSP(ctx.sp);
	j.SetPC(ctx.pc);
	j.SetPstate(ctx.pstate);
	j.SetFpcr(ctx.fpcr);
	j.SetFpsr(ctx.fpsr);
	std::array<Dynarmic::A64::Vector, 32> v;
	std::memcpy(v.data(), ctx.v.data(), sizeof(ctx.v));
	j.SetVectors(v);
	m_tpidr = ctx.tpidr;
	// a thread that lost the CPU between LDXR and STXR must see its STXR fail
	j.ClearExclusiveState();
	m_jit->monitor.Clear();
}

uint64_t spike3_cpu::reg(int n) const { return m_jit->jit->GetRegister(size_t(n)); }
void spike3_cpu::set_reg(int n, uint64_t value) { m_jit->jit->SetRegister(size_t(n), value); }
uint64_t spike3_cpu::vlow(int n) const { return m_jit->jit->GetVector(size_t(n))[0]; }
void spike3_cpu::set_vlow(int n, uint64_t value) { m_jit->jit->SetVector(size_t(n), Dynarmic::A64::Vector{ value, 0 }); }
uint64_t spike3_cpu::sp() const { return m_jit->jit->GetSP(); }
void spike3_cpu::set_sp(uint64_t value) { m_jit->jit->SetSP(value); }
uint64_t spike3_cpu::pc() const { return m_jit->jit->GetPC(); }
void spike3_cpu::set_pc(uint64_t value) { m_jit->jit->SetPC(value); }

// Time is what the thread actually ran: a slice that ends early (a system call that blocks, a
// yield) counts only the instructions before it
int spike3_cpu::run(int cycles)
{
	m_ticks_budget = cycles;
	m_ticks_used = 0;
	m_jit->jit->ClearHalt();
	m_jit->jit->Run();
	return int(m_ticks_used < 1 ? 1 : m_ticks_used);
}

void spike3_cpu::end_slice()
{
	m_ticks_budget = 0;
	m_jit->jit->HaltExecution();
}

void spike3_cpu::eat(int cycles)
{
	m_ticks_used += cycles;
}

void spike3_cpu::invalidate(uint64_t addr, uint64_t len)
{
	m_jit->jit->InvalidateCacheRange(addr, size_t(len));
}
