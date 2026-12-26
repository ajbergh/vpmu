// license:BSD-3-Clause

// PinMAME Spike 3 subsystem - the game's own device tables: its switches, drivers (coils, motors) and
// lamps, each with its manual callout and its board and pin, found by their structure in the loaded
// program image
//
// The game keeps a master device table (AArch64: 0x50-byte records: a pointer to the upper-case name,
// one to a name structure whose first word is the proper-case name, then u16 matrix group, position,
// class (1 switch, 2 driver, 3 lamp) and type) and one object array per class (a u16 manual test
// callout and a u16 index back into the master table). Kiki's profile tools detect the same three
// tables by structure (tools/profilegen/build_inventory.py); this is the same method on the live
// image: the master table by its run of records with printable names, each class's object array as
// the run of records (its class's stride) that joins to the most distinct class records, and the
// physical board from the matrix group.

#pragma once

#include <cstdint>
#include <string>
#include <vector>

class spike3_memory;

struct spike3_device_row
{
	int kind = 0;              // 1 switch, 2 driver, 3 lamp
	std::string name;          // the proper-case name ("Trough 1")
	std::string upper;         // the upper-case name
	uint16_t manual_id = 0;    // the Stern manual / test-menu callout (cabinet switches: 1000 + N)
	uint16_t master_index = 0;
	uint16_t group = 0, pos = 0, type = 0;
	int node = -1;             // the physical board (its node-bus slot: 0, 1, 8, 9, 10)
	int bit = 0;               // the pin on the board: a switch's input K (the master's position), else its position
	int sw_id = 0;             // a switch's runtime number: its ordinal (1-based) among the program's switches
};

struct spike3_inventory
{
	bool found = false;
	uint64_t master_base = 0;
	uint32_t master_count = 0;
	uint64_t class_base[4] = {}, class_count[4] = {}; // per class 1..3
	std::vector<spike3_device_row> switches, drivers, lamps;
	// A switch by its manual callout (the Stern service-manual / test-menu number: Start Button 93, Left
	// Coin 96, Trough 1 20 on AC/DC), null when there is none
	const spike3_device_row *find_switch(uint16_t manual_id) const;
};

// Finds the tables in the program image [image_base, image_end) of `mem` (its data, as the game has
// built it by the time this is called). `folder`/`version` select a title's matrix-group corrections
// for the special topper's banks (spike3_profiles.h: Pokemon Magikarp topper).
spike3_inventory spike3_find_inventory(spike3_memory &mem, uint64_t image_base, uint64_t image_end,
	const std::string &folder = "", const std::string &version = "");
