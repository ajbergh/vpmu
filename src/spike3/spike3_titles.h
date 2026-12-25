// license:BSD-3-Clause

// PinMAME Spike 3 subsystem - what each title's cabinet holds: its node boards.
//
// A title's boards are a property of the physical machine, not of its program: which slots answer on the
// node bus, the chip each board runs, and the firmware family its image is named for. The facts here come
// from the Kiki project's per-title profiles (src/games/spike3/<TITLE>/<version>/machine_profile.c, the
// nodebus slot table: slot, LPC chip id, role) and were checked against the .hex images each title carries
// and against its run (the game's GetVersion probe names each board's chip, and the .hex header carries
// the family byte the reply ends with). The board lists are the same across a title's releases so far; a
// title without an entry gets no boards, and the game reports the node bus missing.

#pragma once

#include "spike3_devices.h"

#include <string>
#include <vector>

namespace spike3_titles {

// The node boards of the title whose folder under /games is `folder` ("ac_dc_remastered", ...); empty
// when the title is not known here
std::vector<spike3_machine::board> boards_for(const std::string &folder);

} // namespace spike3_titles
