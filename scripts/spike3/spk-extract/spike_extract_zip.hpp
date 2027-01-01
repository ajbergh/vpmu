// Streaming stored ZIP writer for direct ext4/LUKS extraction.

#pragma once

#include "spike_extract.hpp"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace spike3::extract::image {

struct ZipStreamEntry {
   std::string name;
   std::uint64_t size = 0;
   std::function<void(const std::function<void(const std::uint8_t*, std::size_t)>&)> read;
};

Result write_stored_zip(const std::filesystem::path& target,
                        std::vector<ZipStreamEntry>& entries,
                        const std::function<void(double)>& progress = {});

} // namespace spike3::extract::image
