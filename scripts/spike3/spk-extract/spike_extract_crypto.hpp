// LUKS2 / AES-XTS section of the C++ spike_extract replacement.
//
// Planned port of spike_extract.py: _aes_xts, _xts_decrypt, _af_merge, luks2_unlock,
// and Luks2Reader. The existing rombuild AES/SHA-256 primitives will be reused once
// this section is implemented.

#pragma once

#include "spike_extract.hpp"

#include <cstddef>
#include <cstdint>
#include <span>
#include <filesystem>

namespace spike3::extract::crypto {

// Decrypts one 512-byte-sector-aligned buffer with AES-XTS (plain64, 16 MiB data offset).
Result aes_xts_decrypt(std::span<const std::uint8_t> key,
                       std::uint64_t sector0,
                       std::span<const std::uint8_t> input,
                       std::vector<std::uint8_t>& output);

// Derives a key with PBKDF2-HMAC-SHA256.
Result pbkdf2_hmac_sha256(std::span<const std::uint8_t> password,
                          std::span<const std::uint8_t> salt,
                          std::uint32_t iterations,
                          std::size_t key_size,
                          std::vector<std::uint8_t>& output);

// Unlocks the LUKS2 partition at `partition_offset` in `image` and returns the
// decrypted ext4 filesystem view. Implemented after the metadata parser lands.
Result unlock_luks2(const std::filesystem::path& image,
                    std::uint64_t partition_offset,
                    const std::filesystem::path& key_file);

} // namespace spike3::extract::crypto
