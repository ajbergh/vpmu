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

std::vector<spike3_machine::board> boards_for(const std::string &folder)
{
	using board = spike3_machine::board;
	if (folder == "transformers_mtmte_le") {
		// the cabinet board and the two playfield boards (Kiki: TRANSFORMERS_MTMTE_LE 0.86.0/0.87.0, slots 1, 8, 9;
		// the QR reader at slot 4 is not fitted here yet)
		return {
			board{ 1, 0x042D502B, "pinnode", "LPC1112_101", false, false },
			board{ 8, 0x042D502B, "pinnode", "LPC1112_101", false, false },
			board{ 9, 0x042D502B, "pinnode", "LPC1112_101", false, false },
		};
	}
	if (folder == "ac_dc_remastered") {
		// AC/DC Remastered 0.87.0 (Kiki: AC_DC_REMASTERED/0.87.0): the cabinet board (slot 1, LPC1112/101), the QR
		// reader (slot 4), the backbox LED board (slot 7, ws2812node) and the three playfield boards (8, 9, 10,
		// LPC1313)
		return {
			board{ 1, 0x042D502B, "pinnode", "LPC1112_101", false, false },
			board{ 4, 0x00140040, "node4", "LPC1124_303", false, true },
			board{ 7, 0x2C40102B, "ws2812node", "LPC1313", false, false },
			board{ 8, 0x2C40102B, "pinnode", "LPC1313", false, false },
			board{ 9, 0x2C40102B, "pinnode", "LPC1313", false, false },
			board{ 10, 0x2C40102B, "pinnode", "LPC1313", false, false },
		};
	}
	return {};
}

} // namespace spike3_titles
