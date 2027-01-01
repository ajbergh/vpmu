#include "spike_extract_win.hpp"

namespace spike3::extract::win {

Result materialize_links(const std::filesystem::path&, bool)
{
   return Result::failure("spike_extract: Windows link materialization is not ported yet");
}

Result relink_kiki_root(const std::filesystem::path&,
                        const std::filesystem::path&,
                        const std::filesystem::path&)
{
   return Result::failure("spike_extract: root relinking is not ported yet");
}

} // namespace spike3::extract::win
