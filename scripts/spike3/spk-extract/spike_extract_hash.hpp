// Streaming MD5/SHA-1/SHA-256 and HMAC-SHA1/SHA-256 for the native extractor.

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace spike3::extract::hash {

std::string hex(std::span<const std::uint8_t> bytes);
std::string hex(const std::vector<std::uint8_t>& bytes);

class Md5 {
public:
   Md5();
   void update(const void* data, std::size_t size);
   void update(std::span<const std::uint8_t> data) { update(data.data(), data.size()); }
   std::array<std::uint8_t, 16> finish();
   std::string hex_finish();

private:
   void block(const std::uint8_t* p);
   std::uint32_t _h[4];
   std::uint64_t _size = 0;
   std::uint8_t _buf[64] = {};
   std::size_t _used = 0;
};

class Sha1 {
public:
   Sha1();
   void update(const void* data, std::size_t size);
   void update(std::span<const std::uint8_t> data) { update(data.data(), data.size()); }
   std::array<std::uint8_t, 20> finish();
   std::string hex_finish();

private:
   void block(const std::uint8_t* p);
   std::uint32_t _h[5];
   std::uint64_t _size = 0;
   std::uint8_t _buf[64] = {};
   std::size_t _used = 0;
};

class Sha256 {
public:
   Sha256();
   void update(const void* data, std::size_t size);
   void update(std::span<const std::uint8_t> data) { update(data.data(), data.size()); }
   std::array<std::uint8_t, 32> finish();
   std::string hex_finish();

private:
   void block(const std::uint8_t* p);
   std::uint32_t _h[8];
   std::uint64_t _size = 0;
   std::uint8_t _buf[64] = {};
   std::size_t _used = 0;
};

std::array<std::uint8_t, 20> hmac_sha1(std::span<const std::uint8_t> key,
                                       std::span<const std::uint8_t> data);
std::array<std::uint8_t, 20> hmac_sha1(std::span<const std::uint8_t> key, const void* data, std::size_t size);
std::array<std::uint8_t, 32> hmac_sha256(std::span<const std::uint8_t> key,
                                         std::span<const std::uint8_t> data);

} // namespace spike3::extract::hash
