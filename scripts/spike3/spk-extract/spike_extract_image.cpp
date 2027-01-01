#include "spike_extract_image.hpp"

namespace spike3::extract::image {

Platform detect_platform(const std::filesystem::path&)
{
   return Platform::unknown;
}

Result list_partitions(const std::filesystem::path&, bool)
{
   return Result::failure("spike_extract: partition inspection is not ported yet");
}

Result inspect_kiki_root(const std::filesystem::path&,
                         RootInspection&,
                         bool)
{
   return Result::failure("spike_extract: root inspection is not ported yet");
}

Result inspect_kiki_library(const std::filesystem::path&, bool, int)
{
   return Result::failure("spike_extract: library inspection is not ported yet");
}

Result extract_kiki_spike3(const ExtractRequest&)
{
   return Result::failure("spike_extract: Spike 3 card extraction is not ported yet");
}

} // namespace spike3::extract::image
