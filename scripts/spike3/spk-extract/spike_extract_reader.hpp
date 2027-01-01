// Random-access byte reader shared by plain images, FAT/ext, and LUKS2 views.

#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace spike3::extract {

class Reader {
public:
   virtual ~Reader() = default;
   virtual std::vector<std::uint8_t> pread(std::uint64_t pos, std::size_t size) = 0;
};

} // namespace spike3::extract
