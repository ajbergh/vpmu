// license:BSD-3-Clause
// Standalone: clang++ -std=c++20 test_outputs.cpp spike3_outputs.cpp -o test_outputs
#include "spike3_outputs.h"
#include <cassert>

int main()
{
	spike3_inventory inv;
	inv.found = true;
	inv.drivers = { { .manual_id = 5, .node = 8, .bit = 3 }, { .manual_id = 5, .node = 10, .bit = 6 } };
	inv.lamps = { { .manual_id = 1, .node = 8, .bit = 0 } };
	spike3_outputs outputs;
	outputs.start({});
	outputs.pokemon_servos = true;
	int pulses = 0;
	outputs.on_pulse = [&](const std::string &) { pulses++; };
	uint8_t sol[73], lamps[2];
	auto sample = [&](uint64_t ms) { outputs.sample(ms * 1000000, sol, sizeof(sol), lamps, sizeof(lamps)); };
	const uint8_t check[] = {0x40, 3, 255, 1, 0, 0, 0, 0, 0, 0, 0};
	outputs.frame(inv, 8, check, sizeof(check), 0);
	sample(0);
	assert(!sol[5] && !pulses);
	const uint8_t servo[] = {0x40, 6, 97, 244, 1, 97, 16, 39, 0, 0, 0};
	const uint8_t sling[] = {0x40, 3, 245, 30, 0, 40, 50, 0, 0, 0, 0};
	outputs.frame(inv, 10, servo, sizeof(servo), 0);
	outputs.frame(inv, 8, sling, sizeof(sling), 0);
	sample(29);
	assert(sol[5] == 245 && sol[65] == 97);
	sample(30);
	assert(sol[5] == 40);
	sample(80);
	assert(!sol[5] && sol[65] == 97);
	uint8_t fade[] = {0xc0, 0, 0, 10, 200, 0};
	outputs.frame(inv, 8, fade, sizeof(fade), 0);
	sample(80);
	assert(lamps[1] == 100);
	fade[4] = 0;
	outputs.frame(inv, 8, fade, sizeof(fade), 80000000);
	sample(160);
	assert(lamps[1] == 50);
	sample(240);
	assert(!lamps[1]);
}
