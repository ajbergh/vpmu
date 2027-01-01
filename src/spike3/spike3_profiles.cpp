// license:BSD-3-Clause

// PinMAME Spike 3 subsystem - per-title facts from Kiki machine profiles. See spike3_profiles.h
//
// Kiki's profiles for every Spike 3 version carry:
//  - rest_closed_switch_ids: Pokemon LE 0.81.0-0.88.0 and Pokemon Pro 0.85.0 close manual 60
//    ("Meowth Up") at rest; no Spike 3 profile has rest_open_switch_ids.
//  - game_held_driver_addresses: Pokemon LE lists 8-DR-6 ("Trap Door") and 9-DR-0 ("Top Gate"):
//    a 0x40 long fire has no auto-expiry and stays energized until the game's 0x4D CoilStop.
//  - topper_lamp_slot: the Magikarp topper's LED bank is slot 12 on Pokemon LE 0.83.0+ and
//    Pokemon Pro 0.85.0. Its optional node-bus package (and Star Wars 0.97.0's C-3PO package)
//    is fitted by default in spike3_titles::boards_for; profiles record it in optional_topper.
//  - secondary_display: Fallout LE 0.80.0 and Fallout Pro 0.80.0/0.81.0 declare a second physical
//    display, the 800x480 "Playfield LCD" on the synthetic KMS card's second CRTC (fb_index 1).
//    None of the current titles mirrors it; secondary_mirrored is for mirrored topper displays.

#include "spike3_profiles.h"

#include <cstdio>

namespace spike3_profiles {

namespace {

bool version_at_least(const std::string &version, int major, int minor)
{
	int got_major = 0, got_minor = 0, got_patch = 0;
	if (std::sscanf(version.c_str(), "%d.%d.%d", &got_major, &got_minor, &got_patch) < 2) return false;
	return got_major != major ? got_major > major : got_minor >= minor;
}

} // anonymous namespace

const facts &for_set(const std::string &folder, const std::string &version)
{
	static const facts none;
	static const facts pokemon_le = {
		{ 60 },
		{ { 8, 6 }, { 9, 0 } },
		12,
		0, 0,
		true,
	};
	static const facts pokemon_le_early = {
		{ 60 },
		{ { 8, 6 }, { 9, 0 } },
		0,
		0, 0,
		false,
	};
	static const facts pokemon_pro = {
		{ 60 },
		{},
		12,
		0, 0,
		true,
	};
	static const facts fallout = {
		{},
		{},
		0,
		800,
		480,
		false,
	};
	static const facts star_wars = {
		{},
		{},
		0,
		0, 0,
		true,
	};
	if (folder == "pokemon_le")
	{
		if (!version.empty() && !version_at_least(version, 0, 83)) return pokemon_le_early;
		return pokemon_le;
	}
	if (folder == "pokemon_pro") return pokemon_pro;
	if (folder == "fallout_le" || folder == "fallout_pro") return fallout;
	if (folder == "star_wars_2025_le" && version == "0.97.0") return star_wars;
	return none;
}

int topper_group_node(const std::string &folder, const std::string &version, int group, int fallback)
{
	if (folder == "pokemon_le" && (version.empty() || version_at_least(version, 0, 83)) && group == 10) return 12;
	if (folder == "pokemon_pro")
	{
		if (group == 9) return 12;
		if (group == 10) return 13;
	}
	// Transformers and Walking Dead have no playfield node 10 in their directory: their
	// ninth and tenth groups are the topper's ws2812node (12) and pin node (13)
	if ((folder == "transformers_mtmte_le" || folder == "walking_dead_remastered_le"))
	{
		if (group == 9) return 12;
		if (group == 10) return 13;
	}
	return fallback;
}

#include "spike3_profiles_nodebus.inc"

const nodebus_profile *nodebus_for_set(const std::string &folder, const std::string &version)
{
	const nodebus_profile *found = nullptr;
	for (const nodebus_profile &p : PROFILE_NODEBUS) {
		if (folder != p.folder) continue;
		if (!version.empty()) {
			if (version != p.version) continue;
			found = &p;
			break;
		}
		if (found) return nullptr; // more than one release of this folder: no unambiguous fallback
		found = &p;
	}
	return found;
}

bool qr_f9_identity_verified(const std::string &folder, const std::string &version)
{
	if (folder == "ac_dc_remastered" || folder == "fallout_le" || folder == "fallout_pro" || folder == "pokemon_pro")
		return true;
	if (folder == "pokemon_le") return version_at_least(version, 0, 85);
	if (folder == "star_wars_2025_le") return version == "0.97.0";
	if (folder == "walking_dead_remastered_le") return version == "0.93.0";
	return false;
}

} // namespace spike3_profiles
