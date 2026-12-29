// license:BSD-3-Clause

// PinMAME Spike 3 subsystem - each title's node boards. See spike3_titles.h
//
// The chip ids are NXP's part identification registers, as the protocol's LPC chip table lists them:
//   0x042D502B  LPC1112FHN33/101       0x2C40102B  LPC1313FHN33 (also LPC1313FBD48)
//   0x00140040  LPC1124JBD48/303 (the QR reader board's node4 image)
// The firmware family is the name the title's .hex files carry before the chip token ("pinnode",
// "ws2812node", "node4"), and the chip token is the one the board's image is built for.

#include "spike3_titles.h"

#include <cstdio>

namespace spike3_titles {

namespace {

bool version_at_least(const std::string &version, int major, int minor)
{
	int got_major = 0, got_minor = 0, got_patch = 0;
	if (std::sscanf(version.c_str(), "%d.%d.%d", &got_major, &got_minor, &got_patch) < 2) return false;
	return got_major != major ? got_major > major : got_minor >= minor;
}

} // anonymous namespace

std::vector<spike3_machine::board> boards_for(const std::string &folder, bool newer_playfield,
	const std::string &version)
{
	using board = spike3_machine::board;
	const bool acdc = folder == "ac_dc_remastered", star = folder == "star_wars_2025_le";
	const bool pokemon_le = folder == "pokemon_le", pokemon_pro = folder == "pokemon_pro";
	if (!acdc && !star && folder != "transformers_mtmte_le" && folder != "walking_dead_remastered_le"
		&& !pokemon_le && !pokemon_pro && folder != "fallout_le" && folder != "fallout_pro") return {};
	std::vector<board> result;
	auto add = [&](uint8_t slot, const char *family, bool large) {
		result.push_back(board{ slot, large ? 0x2C40102Bu : 0x042D502Bu, family, large ? "LPC1313" : "LPC1112_101" });
	};
	add(1, "pinnode", false);
	// Every Spike 3 title has the cabinet light strips (node 2) and the backbox speaker lights
	// (node 7) as ws2812node boards in its node directory; the game sends their lamp frames through
	// the netbridge (host commands 0x29/0x2f), not the node bus.
	add(2, "ws2812node", true);
	result.push_back(board{ 4, 0x00140040, "node4", "LPC1124_303", false, true });
	add(7, "ws2812node", true);
	const bool large = acdc || folder == "fallout_pro" || newer_playfield
		|| (pokemon_le && version_at_least(version, 0, 86));
	add(8, "pinnode", large);
	add(9, "pinnode", large);
	if (acdc) add(10, "pinnode", true);
	if (pokemon_le || folder == "fallout_le") add(10, "pinnode", folder == "fallout_le");
	// Star Wars LE 0.85.0 populates its topper boards (Kiki's STARWARS_LE/0.85.0 populated_slot table);
	// 0.97.0's slots 13/14/15 are an optional slot package, off by default like its profile.
	if (star && version == "0.85.0")
	{
		add(10, "pinnode", false);      // role UNKNOWN in the profile: LPC1112 pin node
		add(12, "ws2812node", true);
		add(13, "pinnode", false);      // topper servo node (TOPPER_SERVO)
		add(14, "ws2812node", true);
	}
	return result;
}

} // namespace spike3_titles
