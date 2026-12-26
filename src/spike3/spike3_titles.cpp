// license:BSD-3-Clause

// PinMAME Spike 3 subsystem - each title's node boards. See spike3_titles.h
//
// The chip ids are NXP's part identification registers, as the protocol's LPC chip table lists them:
//   0x042D502B  LPC1112FHN33/101       0x2C40102B  LPC1313FHN33 (also LPC1313FBD48)
//   0x00140040  LPC1124JBD48/303 (the QR reader board's node4 image)
// The firmware family is the name the title's .hex files carry before the chip token ("pinnode",
// "ws2812node", "node4"), and the chip token is the one the board's image is built for.

#include "spike3_titles.h"

namespace spike3_titles {

std::vector<spike3_machine::board> boards_for(const std::string &folder, bool newer_playfield)
{
	using board = spike3_machine::board;
	const bool acdc = folder == "ac_dc_remastered", star = folder == "star_wars_2025_le";
	if (!acdc && !star && folder != "transformers_mtmte_le" && folder != "walking_dead_remastered_le"
		&& folder != "pokemon_le" && folder != "pokemon_pro" && folder != "fallout_le" && folder != "fallout_pro") return {};
	std::vector<board> result;
	auto add = [&](uint8_t slot, const char *family, bool large) {
		result.push_back(board{ slot, large ? 0x2C40102Bu : 0x042D502Bu, family, large ? "LPC1313" : "LPC1112_101" });
	};
	add(1, "pinnode", false);
	if (star) add(2, "ws2812node", true);
	result.push_back(board{ 4, 0x00140040, "node4", "LPC1124_303", false, true });
	if (star || acdc) add(7, "ws2812node", true);
	const bool large = acdc || folder == "fallout_pro" || newer_playfield;
	add(8, "pinnode", large);
	add(9, "pinnode", large);
	if (acdc) add(10, "pinnode", true);
	if (folder == "pokemon_le" || folder == "fallout_le") add(10, "spiservonode", folder == "fallout_le");
	return result;
}

} // namespace spike3_titles
