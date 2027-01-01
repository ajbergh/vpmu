// license:BSD-3-Clause
// Standalone: clang++ -std=c++20 test_outputs.cpp spike3_outputs.cpp spike3_titles.cpp -o test_outputs
#include "spike3_outputs.h"
#include "spike3_titles.h"
#include <cassert>
#include <cstdlib>
#include <vector>

static bool has_board(const std::vector<spike3_machine::board> &boards, int slot, bool optional)
{
	for (const auto &b : boards)
		if (b.slot == slot) return b.optional == optional;
	return false;
}

int main()
{
	// Pin the toy environment so inherited SPIKE3_TOYS / SPIKE3_TOYS_AT cannot change these tests.
#ifdef _WIN32
	_putenv_s("SPIKE3_TOYS", "1");
	_putenv_s("SPIKE3_TOYS_AT", "");
#else
	setenv("SPIKE3_TOYS", "1", 1);
	setenv("SPIKE3_TOYS_AT", "", 1);
#endif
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

	// ---- motors, servos, steppers, mechs (0x40/0x45/0x46/0x50/0x31/0x32) ----
	spike3_inventory mech_inv;
	mech_inv.found = true;
	mech_inv.drivers = {
		{ .name = "Machine Motor", .upper = "MACHINE MOTOR", .manual_id = 1, .node = 8, .bit = 0 },
		{ .name = "Machine Stepper", .upper = "MACHINE STEPPER", .manual_id = 3, .node = 9, .bit = 1 },
		{ .name = "Poke Ball Servo", .upper = "POKE BALL SERVO", .manual_id = 5, .node = 10, .bit = 6 },
		{ .name = "Topper Motor", .upper = "TOPPER MOTOR", .manual_id = 2, .node = 12, .bit = 0 },
	};
	spike3_outputs mech_out;
	mech_out.start({});
	// 0x45 CoilShiftData: [driver][count u16][repeat], repeat is the compatibility level/projection
	const uint8_t shift_machine[] = {0x45, 0, 0xf4, 0x01, 90, 0};
	const uint8_t shift_topper[] = {0x45, 0, 0xf4, 0x01, 77, 0};
	mech_out.frame(mech_inv, 8, shift_machine, sizeof(shift_machine), 0);
	mech_out.frame(mech_inv, 12, shift_topper, sizeof(shift_topper), 0);
	// ordering: machine node 8, machine node 9, machine node 10, then topper node 12
	assert(mech_out.mech_count() == 4);
	assert(mech_out.mech(0) == 90 && mech_out.mech(3) == 77 && mech_out.mech(1) == 0 && mech_out.mech(2) == 0);
	assert(mech_out.mech(4) == 0);
	// 0x46 CoilSetMask is an inhibit configuration: bit 0 gates driver 0
	const uint8_t mask_on[] = {0x46, 1, 0, 0};
	mech_out.frame(mech_inv, 8, mask_on, sizeof(mask_on), 0);
	assert(mech_out.mech(0) == 0);
	const uint8_t mask_off[] = {0x46, 0, 0, 0};
	mech_out.frame(mech_inv, 8, mask_off, sizeof(mask_off), 0);
	assert(mech_out.mech(0) == 90);
	// 0x40 long CoilTrigger on a motor driver
	const uint8_t motor_fire[] = {0x40, 0, 200, 100, 0, 0, 0, 0, 0, 0, 0};
	mech_out.frame(mech_inv, 8, motor_fire, sizeof(motor_fire), 1000000);
	assert(mech_out.mech(0) == 200);
	const uint8_t motor_stop[] = {0x4d, 0, 0};
	mech_out.frame(mech_inv, 8, motor_stop, sizeof(motor_stop), 1000000);
	assert(mech_out.mech(0) == 0);
	// servo node: 0x40 long target, 0x45 duty, 0x4d release, 0x42 strobe
	const uint8_t servo_set[] = {0x40, 6, 97, 244, 1, 97, 16, 39, 0, 0, 0};
	mech_out.frame(mech_inv, 10, servo_set, sizeof(servo_set), 0);
	assert(mech_out.mech(2) == 97);
	const uint8_t servo_duty[] = {0x45, 6, 0xf4, 0x01, 88, 0};
	mech_out.frame(mech_inv, 10, servo_duty, sizeof(servo_duty), 0);
	assert(mech_out.mech(2) == 88);
	const uint8_t servo_release[] = {0x4d, 6, 0};
	mech_out.frame(mech_inv, 10, servo_release, sizeof(servo_release), 0);
	assert(mech_out.mech(2) == 0);
	const uint8_t strobe[] = {0x42, 0x10, 0x27, 0, 0, 123, 50, 0};
	mech_out.frame(mech_inv, 10, strobe, sizeof(strobe), 0);
	assert(mech_out.mech(2) == 123);
	const uint8_t strobe_release[] = {0x42, 0, 0, 0, 0};
	mech_out.frame(mech_inv, 10, strobe_release, sizeof(strobe_release), 0);
	assert(mech_out.mech(2) == 0);
	// stepper: 0x32 pinnode set-up, 0x31 relative move +50 at 200 steps/s (250 ms)
	const uint8_t stepper_setup[] = {0x32, 1, 0xc8, 0, 0, 0, 0x47, 0, 0, 0, 0};
	mech_out.frame(mech_inv, 9, stepper_setup, sizeof(stepper_setup), 0);
	const uint8_t stepper_move[] = {0x31, 1, 50, 0, 0x33, 0x33, 0, 0, 0, 0, 0};
	mech_out.frame(mech_inv, 9, stepper_move, sizeof(stepper_move), 0);
	assert(mech_out.mech(1) == 0);
	mech_out.sample(125000000, sol, 0, nullptr, 0);
	assert(mech_out.mech(1) >= 24 && mech_out.mech(1) <= 25);
	mech_out.sample(252000000, sol, 0, nullptr, 0);
	assert(mech_out.mech(1) == 50);
	int stepper_pos = 0;
	uint16_t stepper_progress = 0;
	uint8_t stepper_flags = 0;
	assert(mech_out.stepper_status(9, 1, 252000000, stepper_pos, stepper_progress, stepper_flags));
	assert(stepper_pos == 50 && stepper_progress == 0 && (stepper_flags & 0x01));

	// topper index does not shift a machine mech: same machine-only inventory is still mech 0
	spike3_inventory machine_only = mech_inv;
	machine_only.drivers.resize(1);
	spike3_outputs machine_out;
	machine_out.start({});
	machine_out.frame(machine_only, 8, shift_machine, sizeof(shift_machine), 0);
	assert(machine_out.mech_count() == 1 && machine_out.mech(0) == 90);

	// 0x50 paired motor: [phase A][phase B][enable], both drive lines at 255 when enabled
	spike3_inventory pair_inv;
	pair_inv.found = true;
	pair_inv.lamps = {
		{ .name = "Topper Motor A", .upper = "TOPPER MOTOR A", .manual_id = 600, .node = 12, .bit = 4 },
		{ .name = "Topper Motor B", .upper = "TOPPER MOTOR B", .manual_id = 601, .node = 12, .bit = 5 },
	};
	spike3_outputs pair_out;
	pair_out.start({});
	std::vector<uint8_t> pair_lamps(610, 0);
	const uint8_t pair_on[] = {0x50, 4, 5, 255, 0};
	pair_out.frame(pair_inv, 12, pair_on, sizeof(pair_on), 0);
	pair_out.sample(0, sol, 0, pair_lamps.data(), pair_lamps.size());
	assert(pair_lamps[600] == 255 && pair_lamps[601] == 255);
	assert(pair_out.mech_count() == 1 && pair_out.mech(0) == 255);
	const uint8_t pair_off[] = {0x50, 4, 5, 0, 0};
	pair_out.frame(pair_inv, 12, pair_off, sizeof(pair_off), 0);
	pair_out.sample(0, sol, 0, pair_lamps.data(), pair_lamps.size());
	assert(pair_lamps[600] == 0 && pair_lamps[601] == 0 && pair_out.mech(0) == 0);

	// topper lamps (node 12/14) via the wide strip frame and the node contiguous grammar
	spike3_inventory topper_inv;
	topper_inv.found = true;
	topper_inv.lamps = {
		{ .manual_id = 700, .node = 12, .bit = 3 },
		{ .manual_id = 701, .node = 14, .bit = 20 },
	};
	spike3_outputs topper_out;
	topper_out.start({});
	std::vector<uint8_t> topper_lamps(710, 0);
	const uint8_t topper_contig[] = {0xc0, 3, 0, 0, 201, 0};
	topper_out.frame(topper_inv, 12, topper_contig, sizeof(topper_contig), 0);
	// slot 14 channel 276 (bank 2 * 96 + 84?) - use banked 0x92 prefix for channel 20 + 96*?:
	// channel 20 is bank 0, simple 0x92 index 20 level 222
	const uint8_t topper_wide[] = {0x82, 20, 222, 0, 0};
	topper_out.wide_frame(topper_inv, 14, topper_wide, sizeof(topper_wide), 0);
	topper_out.sample(0, sol, 0, topper_lamps.data(), topper_lamps.size());
	assert(topper_lamps[700] == 201 && topper_lamps[701] == 222);

	// a library-moved toy (Godzilla's shield rule): a coil turns it while it is on and mech is its place
	spike3_inventory toy_inv;
	toy_inv.found = true;
	toy_inv.drivers = { { .name = "Shield Motor", .upper = "SHIELD MOTOR", .manual_id = 12, .node = 8, .bit = 0 } };
	toy_inv.switches = {
		{ .kind = 1, .name = "Shield Motor Open", .upper = "SHIELD MOTOR OPEN", .manual_id = 41, .node = 8, .bit = 0 },
		{ .kind = 1, .name = "Shield Motor Closed", .upper = "SHIELD MOTOR CLOSED", .manual_id = 42, .node = 8, .bit = 1 },
	};
	spike3_outputs toy_out;
	toy_out.start({});
	int toy_open = -1;
	toy_out.on_switch = [&](uint8_t slot, uint8_t bit, bool closed) {
		if (slot == 8 && bit == 0) toy_open = closed ? 1 : 0;
	};
	const uint8_t toy_fire[] = {0x45, 0, 0xe8, 0x03, 100, 0}; // count 1000 ms, level 100
	toy_out.frame(toy_inv, 8, toy_fire, sizeof(toy_fire), 0);
	assert(toy_out.mech(0) == 100 && toy_out.mech(1) == 0);
	assert(toy_open == 1); // the shield rests on Shield Motor Open
	toy_out.sample(1000000000, sol, 0, nullptr, 0);
	assert(toy_out.mech(1) == 120); // a third of the 3 s turn, 0-359 degrees
	assert(toy_open == 0); // it has left the Open switch

	// 0x45 repeat 0 is off, matching sample; 0x41 clear also cancels a running pattern
	spike3_inventory pat_inv;
	pat_inv.found = true;
	pat_inv.drivers = { { .name = "Machine Motor", .upper = "MACHINE MOTOR", .manual_id = 1, .node = 8, .bit = 0 } };
	spike3_outputs pat_out;
	pat_out.start({});
	uint8_t pat_sol[2] = {0, 0};
	const uint8_t pat_zero[] = {0x45, 0, 0xe8, 0x03, 0, 0}; // 1000 ms, repeat 0
	pat_out.frame(pat_inv, 8, pat_zero, sizeof(pat_zero), 0);
	pat_out.sample(0, pat_sol, sizeof(pat_sol), nullptr, 0);
	assert(pat_out.mech(0) == 0 && pat_sol[1] == 0);
	const uint8_t pat_on[] = {0x45, 0, 0xe8, 0x03, 90, 0};
	pat_out.frame(pat_inv, 8, pat_on, sizeof(pat_on), 0);
	pat_out.sample(1000000, pat_sol, sizeof(pat_sol), nullptr, 0);
	assert(pat_out.mech(0) == 90 && pat_sol[1] == 90);
	const uint8_t pat_clear[] = {0x41, 0, 0};
	pat_out.frame(pat_inv, 8, pat_clear, sizeof(pat_clear), 1000000);
	pat_out.sample(1000000, pat_sol, sizeof(pat_sol), nullptr, 0);
	assert(pat_out.mech(0) == 0 && pat_sol[1] == 0);

	// a non-Pokemon servo publishes its target through sample() and mech() past pulse/hold expiry
	spike3_inventory servo_inv;
	servo_inv.found = true;
	servo_inv.drivers = { { .name = "Topper Servo", .upper = "TOPPER SERVO", .manual_id = 20, .node = 13, .bit = 6 } };
	spike3_outputs servo_out;
	servo_out.start({});
	uint8_t servo_sol[32] = {0};
	const uint8_t servo_setpoint[] = {0x40, 6, 120, 10, 0, 0, 0, 0, 0, 0, 0};
	servo_out.frame(servo_inv, 13, servo_setpoint, sizeof(servo_setpoint), 0);
	servo_out.sample(0, servo_sol, sizeof(servo_sol), nullptr, 0);
	assert(servo_sol[20] == 120 && servo_out.mech(0) == 120);
	servo_out.sample(1000000000, servo_sol, sizeof(servo_sol), nullptr, 0);
	assert(servo_sol[20] == 120 && servo_out.mech(0) == 120);
	const uint8_t servo_stop[] = {0x4d, 6, 0};
	servo_out.frame(servo_inv, 13, servo_stop, sizeof(servo_stop), 1000000000);
	servo_out.sample(1000000000, servo_sol, sizeof(servo_sol), nullptr, 0);
	assert(servo_sol[20] == 0 && servo_out.mech(0) == 0);

	// Spike2 mech ordering: machine motors/steppers first (even on a higher slot), then machine toys,
	// then magnets, then the topper group's motors/steppers, toys and magnets.
	spike3_inventory ord_inv;
	ord_inv.found = true;
	ord_inv.drivers = {
		{ .name = "Machine Motor", .upper = "MACHINE MOTOR", .manual_id = 1, .node = 9, .bit = 0 },
		{ .name = "Topper Motor", .upper = "TOPPER MOTOR", .manual_id = 2, .node = 12, .bit = 0 },
	};
	ord_inv.switches = {
		{ .kind = 1, .name = "Orb Motor Home", .upper = "ORB MOTOR HOME", .manual_id = 51, .node = 8, .bit = 0 },
		{ .kind = 1, .name = "Orb Motor Away", .upper = "ORB MOTOR AWAY", .manual_id = 52, .node = 8, .bit = 1 },
	};
	ord_inv.lamps = {
		{ .name = "Motor A Enable-Orb", .upper = "MOTOR A ENABLE-ORB", .manual_id = 53, .node = 8, .bit = 10 },
		{ .name = "Motor A Control 1A-Orb", .upper = "MOTOR A CONTROL 1A-ORB", .manual_id = 54, .node = 8, .bit = 11 },
		{ .name = "Motor A Control 2A-Orb", .upper = "MOTOR A CONTROL 2A-ORB", .manual_id = 55, .node = 8, .bit = 12 },
	};
	spike3_outputs ord_out;
	ord_out.start({});
	const uint8_t ord_machine[] = {0x45, 0, 0xe8, 0x03, 111, 0};
	const uint8_t ord_topper[] = {0x45, 0, 0xe8, 0x03, 222, 0};
	ord_out.frame(ord_inv, 9, ord_machine, sizeof(ord_machine), 0);
	ord_out.frame(ord_inv, 12, ord_topper, sizeof(ord_topper), 0);
	assert(ord_out.mech_count() == 3);
	assert(ord_out.mech(0) == 111);  // machine motor on slot 9, before the machine toy on slot 8
	assert(ord_out.mech(1) == 1000); // the Orb starts at Away (place 1.0)
	assert(ord_out.mech(2) == 222);  // topper motor appended last

	// channel-driven toy: power scales travel by (ref_power + 1) / (power + 1), with soft start
	spike3_inventory shark_inv;
	shark_inv.found = true;
	shark_inv.switches = {
		{ .kind = 1, .name = "Shark Position 1", .upper = "SHARK POSITION 1", .manual_id = 60, .node = 9, .bit = 0 },
		{ .kind = 1, .name = "Shark Position 2", .upper = "SHARK POSITION 2", .manual_id = 61, .node = 9, .bit = 1 },
		{ .kind = 1, .name = "Shark Position 3", .upper = "SHARK POSITION 3", .manual_id = 62, .node = 9, .bit = 2 },
		{ .kind = 1, .name = "Shark Position 4", .upper = "SHARK POSITION 4", .manual_id = 63, .node = 9, .bit = 3 },
		{ .kind = 1, .name = "Shark Position 5", .upper = "SHARK POSITION 5", .manual_id = 64, .node = 9, .bit = 4 },
		{ .kind = 1, .name = "Shark Position 6", .upper = "SHARK POSITION 6", .manual_id = 65, .node = 9, .bit = 5 },
		{ .kind = 1, .name = "Shark Position 7", .upper = "SHARK POSITION 7", .manual_id = 66, .node = 9, .bit = 6 },
	};
	auto shark_run = [&](uint8_t accel, uint8_t power) {
		spike3_outputs out;
		out.start({});
		const uint8_t setup[] = {0x51, 0, 0x40, 0x46, 0, 0, 0, 0, 0, 0, 0, accel, 0};
		const uint8_t run[] = {0x55, 0, 0, 0, power, 0x88, 0x13, 0, 0}; // 5000 ms toward B
		out.frame(shark_inv, 9, setup, sizeof(setup), 0);
		out.frame(shark_inv, 9, run, sizeof(run), 0);
		uint8_t dummy = 0;
		out.sample(500000000, &dummy, 0, nullptr, 0);
		return out.mech(0);
	};
	const int shark_low = shark_run(0, 20);
	const int shark_high = shark_run(0, 83);
	const int shark_soft = shark_run(16, 83);
	assert(shark_low >= 568 && shark_low <= 570);
	assert(shark_high >= 776 && shark_high <= 778);
	assert(shark_soft > shark_low && shark_soft < shark_high); // soft start slows the first 256 ms

	// stepper status uses the request timestamp, reports progress, and clears refused on read
	spike3_inventory st_inv;
	st_inv.found = true;
	st_inv.drivers = { { .name = "Machine Stepper", .upper = "MACHINE STEPPER", .manual_id = 3, .node = 9, .bit = 0 } };
	spike3_outputs st_out;
	st_out.start({});
	const uint8_t st_cfg[] = {0x32, 0, 0, 0xf4, 0x01, 0, 0, 0, 0, 0xc8, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
	st_out.frame(st_inv, 9, st_cfg, sizeof(st_cfg), 0);
	const uint8_t st_move[] = {0x31, 0, 0x2c, 0x01, 0xc8, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
	const uint8_t st_move2[] = {0x31, 0, 0x2c, 0x01, 0xc8, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
	st_out.frame(st_inv, 9, st_move, sizeof(st_move), 0);
	st_out.frame(st_inv, 9, st_move2, sizeof(st_move2), 0); // refused: replace is off
	int st_pos = 0;
	uint16_t st_progress = 0;
	uint8_t st_flags = 0;
	assert(st_out.stepper_status(9, 0, 1300000000, st_pos, st_progress, st_flags));
	assert(st_pos >= 259 && st_pos <= 260);
	assert(st_progress == 1); // (260 * 256) >> 16
	assert((st_flags & 0x22) == 0x22); // moving and refused
	assert(st_out.stepper_status(9, 0, 1300000000, st_pos, st_progress, st_flags));
	assert((st_flags & 0x20) == 0); // refused cleared by the read

	// optional topper packages fitted by default, and removable
	const auto swars97 = spike3_titles::boards_for("star_wars_2025_le", false, "0.97.0");
	assert(has_board(swars97, 13, true) && has_board(swars97, 14, true) && has_board(swars97, 15, true));
	const auto swars97_base = spike3_titles::boards_for("star_wars_2025_le", false, "0.97.0", false);
	assert(!has_board(swars97_base, 13, true) && !has_board(swars97_base, 14, true) && !has_board(swars97_base, 15, true));
	const auto poke87 = spike3_titles::boards_for("pokemon_le", false, "0.87.0");
	assert(has_board(poke87, 12, true) && has_board(poke87, 13, true));
	const auto poke82 = spike3_titles::boards_for("pokemon_le", false, "0.82.0");
	assert(!has_board(poke82, 12, true) && !has_board(poke82, 13, true));
}
