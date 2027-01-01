// Image, partition, ext4/FAT, and inspection section of the C++ spike_extract replacement.
//
// Planned port of spike_extract.py: raw_image_path, partitions, Ext, Fat, sidx,
// inspect_kiki_root/library, dump_ext/dump_fat, extract_kiki_spike3, and the image
// inspection commands.

#pragma once

#include "spike_extract.hpp"

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace spike3::extract::image {

Platform detect_platform(const std::filesystem::path& image);

Result list_partitions(const std::filesystem::path& image, bool json = false);

Result inspect_kiki_root(const std::filesystem::path& root,
                         RootInspection& inspection,
                         bool json = false);

Result inspect_kiki_library(const std::filesystem::path& root,
                            bool json = false,
                            int max_depth = 2);

Result extract_kiki_spike3(const ExtractRequest& request);

} // namespace spike3::extract::image
