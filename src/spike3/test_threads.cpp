// license:BSD-3-Clause
// Standalone: build the spike3_test_threads CMake target (or link like spike3boot).
// Verifies that a scheduler switch in the middle of a block saves and reloads each thread's
// register context independently.
#include "spike3_linux.h"
#include "spike3_memory.h"

#include <cstdint>
#include <cstdio>
#include <memory>

struct spike3_linux_test_access
{
	static void seed(spike3_linux &os, uint64_t page, uint64_t sp_a, uint64_t sp_b)
	{
		os.m_cfg.clock_hz = 1500000000;
		os.m_threads.clear();
		auto a = std::make_unique<spike3_linux::thread>();
		a->tid = 100;
		a->name = "a";
		a->ctx.pc = page;
		a->ctx.sp = sp_a;
		a->ctx.x[0] = 0x10000000;
		auto b = std::make_unique<spike3_linux::thread>();
		b->tid = 101;
		b->name = "b";
		b->ctx.pc = page;
		b->ctx.sp = sp_b;
		b->ctx.x[0] = 0x20000000;
		os.m_threads.push_back(std::move(a));
		os.m_threads.push_back(std::move(b));
		os.m_current = nullptr;
		os.m_cpu_thread = nullptr;
		os.m_status = spike3_linux::status::running;
	}
	static void save_current(spike3_linux &os) { os.m_cpu.save_context(os.m_current->ctx); }
	static void read(spike3_linux &os, size_t i, uint64_t &x0, uint64_t &sp, uint64_t &pc)
	{
		const auto &ctx = os.m_threads[i]->ctx;
		x0 = ctx.x[0];
		sp = ctx.sp;
		pc = ctx.pc;
	}
};

int main()
{
	spike3_memory mem;
	if (!mem.ok()) { std::fprintf(stderr, "spike3_test_threads: guest memory reservation failed\n"); return 1; }
	const uint64_t page = mem.map(0, 0x1000, spike3_memory::PROT_READ | spike3_memory::PROT_WRITE | spike3_memory::PROT_EXEC);
	if (!page) { std::fprintf(stderr, "spike3_test_threads: code page allocation failed\n"); return 1; }
	// add x0, x0, #1; b page (one block looping in place)
	const uint32_t code[2] = { 0x91000400u, 0x17ffffffu };
	if (!mem.write(page, code, sizeof(code))) { std::fprintf(stderr, "spike3_test_threads: code write failed\n"); return 1; }

	spike3_cpu cpu(mem);
	spike3_linux os(cpu, mem);
	const uint64_t sp_a = 0x100000, sp_b = 0x200000;
	spike3_linux_test_access::seed(os, page, sp_a, sp_b);

	// 700000 cycles: thread A runs a full 500000-cycle quantum, then thread B runs 200000 cycles
	// and is stopped in the middle of the same block.
	if (os.run(700000) != spike3_linux::status::running) {
		std::fprintf(stderr, "spike3_test_threads: scheduler stopped early\n");
		return 1;
	}
	spike3_linux_test_access::save_current(os);
	uint64_t ax0 = 0, asp = 0, apc = 0, bx0 = 0, bsp = 0, bpc = 0;
	spike3_linux_test_access::read(os, 0, ax0, asp, apc);
	spike3_linux_test_access::read(os, 1, bx0, bsp, bpc);
	if (!(ax0 > 0x10000000ull && ax0 < 0x20000000ull) || !(bx0 > 0x20000000ull)) {
		std::fprintf(stderr, "spike3_test_threads: x0 context was not preserved across switch\n");
		return 1;
	}
	if (asp != sp_a || bsp != sp_b || apc != bpc) {
		std::fprintf(stderr, "spike3_test_threads: sp/pc context was not preserved across switch\n");
		return 1;
	}
	const uint64_t a_before = ax0, b_before = bx0;

	// Run another quantum: A must resume from its saved x0, not from B's state.
	if (os.run(600000) != spike3_linux::status::running) {
		std::fprintf(stderr, "spike3_test_threads: scheduler stopped early on resume\n");
		return 1;
	}
	spike3_linux_test_access::save_current(os);
	spike3_linux_test_access::read(os, 0, ax0, asp, apc);
	spike3_linux_test_access::read(os, 1, bx0, bsp, bpc);
	if (!(ax0 > a_before && ax0 < 0x20000000ull) || bx0 < b_before) {
		std::fprintf(stderr, "spike3_test_threads: resumed context was lost\n");
		return 1;
	}
	return 0;
}
