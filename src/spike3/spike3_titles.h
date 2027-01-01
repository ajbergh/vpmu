// license:BSD-3-Clause

// PinMAME Spike 3 subsystem - what each title's cabinet holds: its node boards.
//
// A title's boards are a property of the physical machine, not of its program: which slots answer on the
// node bus, the chip each board runs, and the firmware family its image is named for. The facts here come
// from the Kiki project's per-title profiles (src/games/spike3/<TITLE>/<version>/machine_profile.c, the
// nodebus slot table: slot, LPC chip id, role). Pokemon LE changes playfield chips at 0.86.0.
//
// Optional topper packages are fitted by default here, as Spike 2's library now fits optional toppers so
// the game enables its topper modes and reports the topper's lamps and switches. Each optional board
// carries board::optional (Pokemon LE 0.83.0+ / Pro: Magikarp LED node 12 and mech node 13; Star Wars LE
// 0.97.0: C-3PO servo node 13 and light nodes 14/15). Pass fit_optional = false to keep only the base
// populated slots. The optional boards' Kiki identity/calibration/signing blocks are not all modelled.

#pragma once

#include "spike3_devices.h"

#include <string>
#include <vector>

namespace spike3_titles {

// The node boards of the title whose folder under /games is `folder` ("ac_dc_remastered", ...); empty
// when the title is not known here. `version` ("0.85.0", ...) selects a version's boards (Star Wars LE
// 0.85.0 carries its populated topper boards at slots 10/12/13/14; Pokemon LE 0.86.0+ uses LPC1313
// playfield boards). With fit_optional, the profile's optional topper package boards are appended with
// board::optional set (Stars Wars LE 0.97.0 slots 13/14/15; Pokemon LE 0.83.0+ and Pro slots 12/13).
std::vector<spike3_machine::board> boards_for(const std::string &folder, bool newer_playfield = false,
	const std::string &version = "", bool fit_optional = true);

} // namespace spike3_titles
