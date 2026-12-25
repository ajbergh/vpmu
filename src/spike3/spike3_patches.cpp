// license:BSD-3-Clause

// PinMAME Spike 3 subsystem - the title's in-place patches. See spike3_patches.h

#include "spike3_patches.h"
#include "spike3_memory.h"

#include <cstdio>

namespace {

constexpr uint32_t AARCH64_NOP = 0xd503201f, AARCH64_MOV_W0_1 = 0x52800020, AARCH64_MOV_W0_0 = 0x52800000;

struct patch_site { uint64_t va; uint32_t expected, replacement; const char *name; };

// AC/DC Remastered 0.87.0 (Kiki's AC_DC_REMASTERED/0.87.0 machine_profile.c, machine_patch_profile_t
// acdc_patches; the instruction words are the ones that profile verifies)
const patch_site ACDC_0870[] = {
	{ 0x6c4cb0ull, 0x54ffff81u, AARCH64_NOP, "decoder_patch (get_format BNE)" },
	{ 0x30f688ull, 0x9407a692u, AARCH64_MOV_W0_1, "factory identity_init" },
	{ 0x37ccfcull, 0x9405f0f5u, AARCH64_MOV_W0_1, "factory factory_status_cache" },
	{ 0x3a58d0ull, 0x94054e00u, AARCH64_MOV_W0_1, "factory factory_license_gate" },
	{ 0x3a6220ull, 0x94054bacu, AARCH64_MOV_W0_1, "factory factory_license_timeout_gate" },
	{ 0x53a954ull, 0x97fef9dfu, AARCH64_MOV_W0_1, "factory factory_key_status_ui" },
	{ 0x605a14ull, 0x97fbcdafu, AARCH64_MOV_W0_1, "factory ic_guided_setup_ui" },
};

const patch_site *sites_for(const std::string &title, size_t &count)
{
	if (title == "ac_dc_remastered") { count = sizeof(ACDC_0870) / sizeof(ACDC_0870[0]); return ACDC_0870; }
	count = 0;
	return nullptr;
}

} // anonymous namespace

spike3_patch_report spike3_apply_title_patches(spike3_memory &mem, const std::string &title)
{
	spike3_patch_report report;
	size_t count = 0;
	const patch_site *sites = sites_for(title, count);
	if (!sites) return report;
	report.supported = true;
	for (size_t i = 0; i < count; i++) {
		const uint64_t address = spike3_memory::PROGRAM_BASE + sites[i].va;
		uint32_t word = 0;
		if (!mem.get(address, word)) {
			report.refused++;
			report.detail += std::string(report.detail.empty() ? "" : "; ") + sites[i].name + " unreadable";
			continue;
		}
		if (word == sites[i].replacement) {
			report.already++;
			continue;
		}
		if (word != sites[i].expected) {
			char why[160];
			std::snprintf(why, sizeof(why), "%s: found %08x expected %08x", sites[i].name, word, sites[i].expected);
			report.refused++;
			report.detail += std::string(report.detail.empty() ? "" : "; ") + why;
			continue;
		}
		if (!mem.put(address, sites[i].replacement)) {
			report.refused++;
			report.detail += std::string(report.detail.empty() ? "" : "; ") + sites[i].name + " unwritable";
			continue;
		}
		report.applied++;
	}
	return report;
}
