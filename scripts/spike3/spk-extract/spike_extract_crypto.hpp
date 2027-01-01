// LUKS2 / AES-XTS section of the native spike_extract replacement.

#pragma once

#include "spike_extract.hpp"
#include "spike_extract_reader.hpp"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <span>
#include <vector>

namespace spike3::extract::crypto {

Result aes_xts_decrypt(std::span<const std::uint8_t> key,
                       std::uint64_t sector0,
                       std::span<const std::uint8_t> input,
                       std::vector<std::uint8_t>& output,
                       std::uint32_t sector_size = 512);

Result pbkdf2_hmac_sha256(std::span<const std::uint8_t> password,
                          std::span<const std::uint8_t> salt,
                          std::uint32_t iterations,
                          std::size_t key_size,
                          std::vector<std::uint8_t>& output);

struct Luks2Unlock {
   std::uint64_t segment_offset = 0;
   std::vector<std::uint8_t> master_key;
   std::uint32_t sector_size = 512;
};

Result luks2_unlock(Reader& base,
                    std::uint64_t partition_offset,
                    std::span<const std::uint8_t> keyfile,
                    Luks2Unlock& unlocked);

Result unlock_luks2_file(const std::filesystem::path& image,
                         std::uint64_t partition_offset,
                         const std::filesystem::path& key_file,
                         Luks2Unlock& unlocked);

class Luks2Reader : public Reader {
public:
   Luks2Reader(std::shared_ptr<Reader> base, std::uint64_t segment_offset,
               std::vector<std::uint8_t> master_key, std::uint32_t sector_size);
   std::vector<std::uint8_t> pread(std::uint64_t pos, std::size_t size) override;

private:
   std::shared_ptr<Reader> _base;
   std::uint64_t _segment;
   std::vector<std::uint8_t> _key;
   std::uint32_t _sector;
};

} // namespace spike3::extract::crypto
