// license:BSD-3-Clause

// PinMAME Spike 3 subsystem - the per-title facts Kiki's machine profiles carry that are not node
// boards: the switches closed at rest, the coils the game holds until its own release, and the
// optional topper's lamp slot. Facts from Kiki machine_profile.c (no code is copied).

#pragma once

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace spike3_profiles {

struct facts
{
	// Manual callouts the game's profile closes at rest besides the name rule (spike3_devices.cpp)
	std::vector<uint16_t> rest_closed;
	// (slot, driver index) of drivers whose long CoilTrigger must not auto-expire: the game's own
	// 0x4D CoilStop releases them (Kiki game_held_driver_addresses)
	std::vector<std::pair<uint8_t, uint8_t>> game_held;
	// The special topper's LED bank (0 when the profile declares none)
	uint8_t topper_lamp_slot = 0;
	// A second physical display, off its own framebuffer/CRTC (Fallout LE/Pro: 800x480 "Playfield LCD")
	uint16_t secondary_width = 0, secondary_height = 0;
	// The profile declares an optional topper package (Kiki optional_slots): Pokemon LE 0.83.0+
	// (Magikarp, slots 12/13), Pokemon Pro 0.85.0 and Star Wars LE 0.97.0 (C-3PO, slots 13/14/15).
	// boards_for() fits these boards by default, as Spike 2's library fits optional toppers.
	bool optional_topper = false;
	// The secondary display is horizontally mirrored (left/right swapped), for a topper
	// viewed through a mirror as Spike 2's spike2_lcd_topper; false for the current titles
	bool secondary_mirrored = false;
};

// The facts for a title folder ("pokemon_le", ...) and version ("0.87.0"); an empty version matches
// the title's common facts (the rest and held lists are the same on every current Spike 3 version)
const facts &for_set(const std::string &folder, const std::string &version = "");

// Kiki's title-specific matrix-group corrections for the special topper's banks, which its generic
// driver/lamp group map would run off the playfield sequence: Pokemon LE 0.83.0+ lamp group 10 is the
// Magikarp topper LED bank at slot 12; Pokemon Pro 0.85.0 groups 9/10 map to optional slots 12/13.
// Returns `fallback` for every other group/title.
int topper_group_node(const std::string &folder, const std::string &version, int group, int fallback);

// A Kiki profile's machine_nodebus_profile_t facts: the game's own loaded firmware record anchors
// (node record, LPC chip vtable, firmware list head), the record version layout that version reads,
// and its static firmware version fallback (major, minor, patch, family; GetVersion's bytes 1..3 and
// its family byte). Null when the release is not profiled.
struct nodebus_profile
{
	const char *folder = nullptr, *version = nullptr;
	uint64_t node_record_base = 0, node_record_stride = 0;
	uint64_t firmware_list_head = 0, chip_vtable = 0;
	uint32_t chip_vtable_count = 0, chip_vtable_stride = 0;
	uint32_t chip_id_off = 0, chip_key2_off = 0;
	bool image_header = false;       // true: IMAGE_HEADER layout; false: LEGACY layout
	uint8_t firmware_version[4] = { 1, 33, 0, 0 };
};
const nodebus_profile *nodebus_for_set(const std::string &folder, const std::string &version);

// Kiki's qr_f9_identity_verified: the slot-4 QR reader's 0xF9 page-0 identity reports its firmware
// major/minor in response bytes 4 and 5 (the scanner identity contract the IC setup gate reads)
bool qr_f9_identity_verified(const std::string &folder, const std::string &version);

} // namespace spike3_profiles
