// Direct ext4/LUKS-to-zip collection for Spike 3 card imports.

#pragma once

#include "spike_extract.hpp"
#include "spike_extract_filesystem.hpp"

#include <memory>

namespace spike3::extract::image {

Result build_kiki_spike3_zip(const std::shared_ptr<fs::Ext>& rootfs,
                             const std::shared_ptr<fs::Ext>& gamefs,
                             const std::filesystem::path& target,
                             Result& summary,
                             const std::function<void(double)>& progress = {});

} // namespace spike3::extract::image
