// Identify an extracted Spike 3 root and build/link its self-contained ROM set.

#pragma once

#include "spike_extract.hpp"

#include <filesystem>

namespace spike3::extract::image {

Result import_root(const std::filesystem::path& root,
                   const std::filesystem::path& roms,
                   bool make_link);

} // namespace spike3::extract::image
