// Windows path/link handling section of the C++ spike_extract replacement.
//
// Planned port of spike_extract_win.py: extended-path helpers, guest path validation,
// junction/symlink stubs, and relinking an extracted root after materialization.

#pragma once

#include "spike_extract.hpp"

#include <filesystem>

namespace spike3::extract::win {

Result materialize_links(const std::filesystem::path& output,
                         bool partitioned_output);

Result relink_kiki_root(const std::filesystem::path& root,
                        const std::filesystem::path& old_root,
                        const std::filesystem::path& new_root);

} // namespace spike3::extract::win
