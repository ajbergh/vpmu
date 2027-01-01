// license:BSD-3-Clause

// PinMAME Spike 3 subsystem - the title's in-place patches. See spike3_patches.h

#include "spike3_patches.h"
#include "spike3_memory.h"

#include <cstdio>

namespace {

struct patch_site { uint64_t va; uint32_t expected, replacement; const char *name; };
struct patch_profile { const char *folder, *version; const patch_site *sites; size_t count; };

// The tables: each profile's verified patches (Kiki machine_patch_profile_t facts).
#include "spike3_patches_data.inc"

const patch_site *sites_for(const std::string &folder, const std::string &version, size_t &count)
{
	count = 0;
	const patch_profile *found = nullptr;
	for (const patch_profile &p : PATCH_PROFILES) {
		if (folder != p.folder) continue;
		if (!version.empty()) {
			if (version != p.version) continue;
			found = &p;
			break;
		}
		// an empty version is only unambiguous for a /games folder with one profiled release
		if (found) { found = nullptr; break; }
		found = &p;
	}
	if (!found) return nullptr;
	count = found->count;
	return found->sites;
}

} // anonymous namespace

spike3_patch_report spike3_apply_profile_patches(spike3_memory &mem, const std::string &folder, const std::string &version)
{
	spike3_patch_report report;
	size_t count = 0;
	const patch_site *sites = sites_for(folder, version, count);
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

spike3_patch_report spike3_apply_title_patches(spike3_memory &mem, const std::string &title)
{
	return spike3_apply_profile_patches(mem, title, "");
}
