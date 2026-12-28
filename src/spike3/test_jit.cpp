// license:BSD-3-Clause
// Standalone: build the spike3_test_jit CMake target (or link like spike3boot).
// Checks the A64 translate-ahead hooks: block list capture, warm Precompile, checksum invalidation
// and descriptor-format rejection.
#include "spike3_cpu.h"
#include "spike3_memory.h"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

#if defined(_M_X64) || defined(__x86_64__)
namespace {
uint32_t warm_sum(uint64_t desc, const uint8_t *p, size_t n)
{
	uint32_t h = 2166136261u;
	for (int i = 0; i < 8; i++, desc >>= 8) h = (h ^ uint8_t(desc)) * 16777619u;
	while (n--) h = (h ^ *p++) * 16777619u;
	return h;
}
}

int main()
{
#ifdef _WIN32
	_putenv_s("VPMU_JITWARM", "1");
#else
	setenv("VPMU_JITWARM", "1", 1);
#endif
	spike3_memory mem;
	if (!mem.ok()) { std::fprintf(stderr, "spike3_test_jit: guest memory reservation failed\n"); return 1; }
	const uint64_t page = mem.map(0, 0x1000, spike3_memory::PROT_READ | spike3_memory::PROT_WRITE | spike3_memory::PROT_EXEC);
	if (!page) { std::fprintf(stderr, "spike3_test_jit: code page allocation failed\n"); return 1; }
	// add x0, x0, #1; b page (a single block looping back to its start)
	uint32_t code[2] = { 0x91000400u, 0x17ffffffu };
	if (!mem.write(page, code, sizeof(code))) { std::fprintf(stderr, "spike3_test_jit: code write failed\n"); return 1; }

	std::vector<uint8_t> list;
	{
		spike3_cpu cpu(mem);
		cpu.set_pc(page);
		cpu.set_sp(0);
		if (cpu.run(1000) <= 0) { std::fprintf(stderr, "spike3_test_jit: guest slice ran nothing\n"); return 1; }
		list = cpu.blocks();
	}
	if (list.size() < 24 + 16 + 24 + 16) { std::fprintf(stderr, "spike3_test_jit: no block with IR was recorded (%zu bytes)\n", list.size()); return 1; }
	uint32_t count = 0;
	std::memcpy(&count, list.data() + 12, 4);
	if (!count) { std::fprintf(stderr, "spike3_test_jit: block list is empty\n"); return 1; }

	{
		spike3_cpu cpu(mem);
		if (cpu.set_blocks(list.data(), list.size()) != count) {
			std::fprintf(stderr, "spike3_test_jit: block list was not accepted\n");
			return 1;
		}
		if (cpu.warm(100000, 0) < 1) {
			std::fprintf(stderr, "spike3_test_jit: warm translation compiled nothing\n");
			return 1;
		}
		if (!cpu.warm_settled()) {
			std::fprintf(stderr, "spike3_test_jit: warm passes did not settle\n");
			return 1;
		}
		const std::vector<uint8_t> kept = cpu.blocks();
		if (kept.size() != list.size()) {
			std::fprintf(stderr, "spike3_test_jit: kept block list changed size unexpectedly\n");
			return 1;
		}
	}

	// A descriptor list with another magic or format is ignored.
	std::vector<uint8_t> bad_magic = list;
	bad_magic[0] ^= 0xff;
	{
		spike3_cpu cpu(mem);
		if (cpu.set_blocks(bad_magic.data(), bad_magic.size()) != 0) {
			std::fprintf(stderr, "spike3_test_jit: corrupt-magic list was accepted\n");
			return 1;
		}
	}
	std::vector<uint8_t> bad_format = list;
	bad_format[16] ^= 1;
	{
		spike3_cpu cpu(mem);
		if (cpu.set_blocks(bad_format.data(), bad_format.size()) != 0) {
			std::fprintf(stderr, "spike3_test_jit: wrong-format list was accepted\n");
			return 1;
		}
	}
	// An accepted empty list must settle immediately.
	{
		std::vector<uint8_t> empty(list.begin(), list.begin() + 24);
		empty[12] = empty[13] = empty[14] = empty[15] = 0;
		spike3_cpu cpu(mem);
		if (cpu.set_blocks(empty.data(), empty.size()) != 0 || !cpu.warm_settled()) {
			std::fprintf(stderr, "spike3_test_jit: empty block list did not settle\n");
			return 1;
		}
	}
	// A single-stepping descriptor is not a runnable block: Precompile must refuse it even when its checksum matches.
	{
		std::vector<uint8_t> stepping = list;
		uint64_t desc = 0;
		std::memcpy(&desc, stepping.data() + 24, 8);
		desc |= uint64_t(1) << 57;
		std::memcpy(stepping.data() + 24, &desc, 8);
		const uint32_t sum = warm_sum(desc, reinterpret_cast<const uint8_t *>(code), sizeof(code));
		std::memcpy(stepping.data() + 24 + 12, &sum, 4);
		spike3_cpu cpu(mem);
		if (cpu.set_blocks(stepping.data(), stepping.size()) != count || cpu.warm(100000, 0) != 0) {
			std::fprintf(stderr, "spike3_test_jit: single-stepping descriptor was precompiled\n");
			return 1;
		}
	}

	// Changed guest code must not be precompiled from the old checksum; compiling it normally refreshes the entry.
	code[0] = 0x91000800u; // add x0, x0, #2
	if (!mem.write(page, code, sizeof(code))) { std::fprintf(stderr, "spike3_test_jit: code rewrite failed\n"); return 1; }
	{
		spike3_cpu cpu(mem);
		if (cpu.set_blocks(list.data(), list.size()) != count) {
			std::fprintf(stderr, "spike3_test_jit: list was not accepted for checksum test\n");
			return 1;
		}
		if (cpu.warm(100000, 0) != 0) {
			std::fprintf(stderr, "spike3_test_jit: changed code was translated from stale checksum\n");
			return 1;
		}
		cpu.set_pc(page);
		cpu.set_sp(0);
		if (cpu.run(1000) <= 0) {
			std::fprintf(stderr, "spike3_test_jit: changed code did not run\n");
			return 1;
		}
		// The normal compilation must refresh the saved checksum; the deferred entry must then settle.
		if (cpu.warm(100000, 3000) != 0 || !cpu.warm_settled()) {
			std::fprintf(stderr, "spike3_test_jit: refreshed block did not settle\n");
			return 1;
		}
		const std::vector<uint8_t> kept = cpu.blocks();
		if (kept.size() != list.size()) {
			std::fprintf(stderr, "spike3_test_jit: refreshed block was dropped from the list\n");
			return 1;
		}
		uint32_t old_sum = 0, new_sum = 0;
		std::memcpy(&old_sum, list.data() + 24 + 12, 4);
		std::memcpy(&new_sum, kept.data() + 24 + 12, 4);
		if (new_sum == old_sum) {
			std::fprintf(stderr, "spike3_test_jit: stale checksum was not refreshed\n");
			return 1;
		}
	}
	return 0;
}
#else
int main()
{
	std::printf("spike3_test_jit: skipped (translate-ahead hooks are x64 only)\n");
	return 0;
}
#endif
