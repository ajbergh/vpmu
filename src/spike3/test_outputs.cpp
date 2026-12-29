// license:BSD-3-Clause
// Standalone: clang++ -std=c++20 test_outputs.cpp spike3_outputs.cpp -o test_outputs
#include "spike3_outputs.h"
#include <cassert>

int main()
{
	spike3_inventory inv;
	inv.found = true;
	inv.drivers = { { .manual_id = 5, .node = 8, .bit = 3 }, { .manual_id = 5, .node = 10, .bit = 6 },
		{ .manual_id = 16, .node = 8, .bit = 6 } };
	inv.lamps = { { .manual_id = 1, .node = 8, .bit = 0 }, { .manual_id = 1500, .node = 2, .bit = 431 } };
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
	// a profile game-held driver (Pokemon Trap Door 8-DR-6): the long fire latches at its level until 0x4D
	uint8_t heldsol[73];
	outputs.set_game_held({ { 8, 6 } });
	const uint8_t held[] = {0x40, 6, 200, 10, 0, 0, 0, 0, 0, 0, 0};
	outputs.frame(inv, 8, held, sizeof(held), 240000000);
	outputs.sample(2400000000, heldsol, sizeof(heldsol), lamps, sizeof(lamps));
	assert(heldsol[16] == 200);
	const uint8_t stop[] = {0x4d, 6, 0};
	outputs.frame(inv, 8, stop, sizeof(stop), 2400000000);
	outputs.sample(2400000000, heldsol, sizeof(heldsol), lamps, sizeof(lamps));
	assert(!heldsol[16]);
	// a cabinet strip's wide frame (netbridge 0x2f): channel 431 is in bank 4 (384 + 47), and its
	// manual callout 1500 is past the pin nodes' 96 channels and single-byte lookup
	std::vector<uint8_t> wide_lamps(2000, 0);
	const uint8_t ws[] = {0x92, 0x80, 47, 200, 0};
	outputs.wide_frame(inv, 2, ws, sizeof(ws), 2400000000);
	outputs.sample(2400000000, heldsol, sizeof(heldsol), wide_lamps.data(), wide_lamps.size());
	assert(wide_lamps[1500] == 200);
	uint16_t ids[4];
	uint8_t values[4];
	const unsigned dirty = outputs.take_dirty_lamps(ids, values, 4);
	assert(dirty == 1 && ids[0] == 1500 && values[0] == 200);
}
