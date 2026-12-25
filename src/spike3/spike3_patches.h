// license:BSD-3-Clause

// PinMAME Spike 3 subsystem - the title's in-place patches, applied before the program runs, as Kiki's
// Spike 3 runtime applies a profile's patch table (spike3_patches.c, kiki_spike3_apply_profile_patches,
// default mode KIKI_SPIKE3_FACTORY_CONFIG_EMULATED_VALID)
//
//  - The factory config query's call sites are made to return "valid" (MOV W0, #1): the factory config
//    and key live in the board's SPI chip / factory key file, which an emulator does not have, and with
//    the query's answer invalid the game's factory-license gates refuse Start. Kiki's AC/DC 0.87.0
//    profile lists the query's six callers (identity_init, factory_status_cache, factory_license_gate,
//    factory_license_timeout_gate, factory_key_status_ui, ic_guided_setup_ui).
//  - The video decoder's get_format branch (the BNE at 0x6c4cb0 on AC/DC 0.87.0) becomes a NOP: the
//    host's decoder is not the board's V4L2 one (Kiki's "decoder_patch").
//
// A site is patched only when its instruction word is the expected one; anything else is refused and
// reported. Later titles get their own tables (found by structure as the switch tables are).

#pragma once

#include <cstdint>
#include <string>

class spike3_memory;

struct spike3_patch_report
{
	int applied = 0, already = 0, refused = 0;
	bool supported = false;
	std::string detail; // "patched factory_license_gate; refused ... (found 0x... expected 0x...)"
};

// The title's patches by its folder name ("ac_dc_remastered"); `supported` false for an unknown title
spike3_patch_report spike3_apply_title_patches(spike3_memory &mem, const std::string &title);
