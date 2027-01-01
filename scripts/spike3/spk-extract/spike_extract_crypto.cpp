#include "spike_extract_crypto.hpp"

#include <utility>

namespace spike3::extract::crypto {

Result aes_xts_decrypt(std::span<const std::uint8_t>,
                       std::uint64_t,
                       std::span<const std::uint8_t>,
                       std::vector<std::uint8_t>&)
{
   return Result::failure("spike_extract: AES-XTS decryption is not ported yet");
}

Result pbkdf2_hmac_sha256(std::span<const std::uint8_t>,
                          std::span<const std::uint8_t>,
                          std::uint32_t,
                          std::size_t,
                          std::vector<std::uint8_t>&)
{
   return Result::failure("spike_extract: PBKDF2-HMAC-SHA256 is not ported yet");
}

Result unlock_luks2(const std::filesystem::path&,
                    std::uint64_t,
                    const std::filesystem::path&)
{
   return Result::failure("spike_extract: LUKS2 unlock is not ported yet");
}

} // namespace spike3::extract::crypto
