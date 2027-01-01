#include "spike_extract_hash.hpp"

#include <algorithm>
#include <cstring>
#include <iomanip>
#include <sstream>

namespace spike3::extract::hash {

namespace {

inline std::uint32_t load_le32(const std::uint8_t* p)
{
   return std::uint32_t(p[0]) | (std::uint32_t(p[1]) << 8) | (std::uint32_t(p[2]) << 16) |
      (std::uint32_t(p[3]) << 24);
}

inline std::uint32_t load_be32(const std::uint8_t* p)
{
   return (std::uint32_t(p[0]) << 24) | (std::uint32_t(p[1]) << 16) | (std::uint32_t(p[2]) << 8) |
      std::uint32_t(p[3]);
}

inline void store_le32(std::uint8_t* p, std::uint32_t v)
{
   p[0] = std::uint8_t(v);
   p[1] = std::uint8_t(v >> 8);
   p[2] = std::uint8_t(v >> 16);
   p[3] = std::uint8_t(v >> 24);
}

inline void store_be32(std::uint8_t* p, std::uint32_t v)
{
   p[0] = std::uint8_t(v >> 24);
   p[1] = std::uint8_t(v >> 16);
   p[2] = std::uint8_t(v >> 8);
   p[3] = std::uint8_t(v);
}

inline std::uint32_t rol32(std::uint32_t x, unsigned n)
{
   return (x << n) | (x >> (32 - n));
}

inline std::uint32_t ror32(std::uint32_t x, unsigned n)
{
   return (x >> n) | (x << (32 - n));
}

template <class Engine>
void pad_and_finish(Engine& engine, std::uint8_t* buf, std::size_t& used, std::uint64_t size,
                    bool big_endian_length)
{
   const std::uint64_t bits = size * 8;
   buf[used++] = 0x80;
   if (used > 56) {
      while (used < 64) buf[used++] = 0;
      engine.block(buf);
      used = 0;
   }
   while (used < 56) buf[used++] = 0;
   if (big_endian_length) {
      for (int i = 0; i < 8; ++i)
         buf[56 + i] = std::uint8_t(bits >> (56 - 8 * i));
   } else {
      for (int i = 0; i < 8; ++i)
         buf[56 + i] = std::uint8_t(bits >> (8 * i));
   }
   engine.block(buf);
}

} // namespace

std::string hex(std::span<const std::uint8_t> bytes)
{
   static const char* digits = "0123456789abcdef";
   std::string out;
   out.reserve(bytes.size() * 2);
   for (std::uint8_t b : bytes) {
      out.push_back(digits[b >> 4]);
      out.push_back(digits[b & 15]);
   }
   return out;
}

std::string hex(const std::vector<std::uint8_t>& bytes)
{
   return hex(std::span<const std::uint8_t>(bytes));
}

// ------------------------------------------------------------------ MD5

Md5::Md5()
{
   _h[0] = 0x67452301;
   _h[1] = 0xefcdab89;
   _h[2] = 0x98badcfe;
   _h[3] = 0x10325476;
}

void Md5::update(const void* data, std::size_t size)
{
   const auto* p = static_cast<const std::uint8_t*>(data);
   _size += size;
   while (size) {
      const std::size_t take = std::min(size, std::size_t(64) - _used);
      std::memcpy(_buf + _used, p, take);
      _used += take;
      p += take;
      size -= take;
      if (_used == 64) {
         block(_buf);
         _used = 0;
      }
   }
}

void Md5::block(const std::uint8_t* p)
{
   static const std::uint32_t K[64] = {
      0xd76aa478, 0xe8c7b756, 0x242070db, 0xc1bdceee, 0xf57c0faf, 0x4787c62a, 0xa8304613, 0xfd469501,
      0x698098d8, 0x8b44f7af, 0xffff5bb1, 0x895cd7be, 0x6b901122, 0xfd987193, 0xa679438e, 0x49b40821,
      0xf61e2562, 0xc040b340, 0x265e5a51, 0xe9b6c7aa, 0xd62f105d, 0x02441453, 0xd8a1e681, 0xe7d3fbc8,
      0x21e1cde6, 0xc33707d6, 0xf4d50d87, 0x455a14ed, 0xa9e3e905, 0xfcefa3f8, 0x676f02d9, 0x8d2a4c8a,
      0xfffa3942, 0x8771f681, 0x6d9d6122, 0xfde5380c, 0xa4beea44, 0x4bdecfa9, 0xf6bb4b60, 0xbebfbc70,
      0x289b7ec6, 0xeaa127fa, 0xd4ef3085, 0x04881d05, 0xd9d4d039, 0xe6db99e5, 0x1fa27cf8, 0xc4ac5665,
      0xf4292244, 0x432aff97, 0xab9423a7, 0xfc93a039, 0x655b59c3, 0x8f0ccc92, 0xffeff47d, 0x85845dd1,
      0x6fa87e4f, 0xfe2ce6e0, 0xa3014314, 0x4e0811a1, 0xf7537e82, 0xbd3af235, 0x2ad7d2bb, 0xeb86d391};
   static const unsigned S[64] = {
      7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22,
      5, 9, 14, 20, 5, 9, 14, 20, 5, 9, 14, 20, 5, 9, 14, 20,
      4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23,
      6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21};
   std::uint32_t w[16];
   for (int i = 0; i < 16; ++i) w[i] = load_le32(p + 4 * i);
   std::uint32_t a = _h[0], b = _h[1], c = _h[2], d = _h[3];
   for (int i = 0; i < 64; ++i) {
      std::uint32_t f, g;
      if (i < 16) { f = (b & c) | (~b & d); g = std::uint32_t(i); }
      else if (i < 32) { f = (d & b) | (~d & c); g = std::uint32_t((5 * i + 1) % 16); }
      else if (i < 48) { f = b ^ c ^ d; g = std::uint32_t((3 * i + 5) % 16); }
      else { f = c ^ (b | ~d); g = std::uint32_t((7 * i) % 16); }
      const std::uint32_t next = d;
      d = c;
      c = b;
      b += rol32(a + f + K[i] + w[g], S[i]);
      a = next;
   }
   _h[0] += a; _h[1] += b; _h[2] += c; _h[3] += d;
}

std::array<std::uint8_t, 16> Md5::finish()
{
   struct Access : Md5 {
      static void run(Md5& m)
      {
         const std::uint64_t bits = m._size * 8;
         m._buf[m._used++] = 0x80;
         if (m._used > 56) {
            while (m._used < 64) m._buf[m._used++] = 0;
            m.block(m._buf);
            m._used = 0;
         }
         while (m._used < 56) m._buf[m._used++] = 0;
         for (int i = 0; i < 8; ++i) m._buf[56 + i] = std::uint8_t(bits >> (8 * i));
         m.block(m._buf);
      }
   };
   Access::run(*this);
   std::array<std::uint8_t, 16> out{};
   for (int i = 0; i < 4; ++i) store_le32(out.data() + 4 * i, _h[i]);
   return out;
}

std::string Md5::hex_finish()
{
   const auto digest = finish();
   return hex(std::span<const std::uint8_t>(digest));
}

// ------------------------------------------------------------------ SHA-1

Sha1::Sha1()
{
   _h[0] = 0x67452301;
   _h[1] = 0xefcdab89;
   _h[2] = 0x98badcfe;
   _h[3] = 0x10325476;
   _h[4] = 0xc3d2e1f0;
}

void Sha1::update(const void* data, std::size_t size)
{
   const auto* p = static_cast<const std::uint8_t*>(data);
   _size += size;
   while (size) {
      const std::size_t take = std::min(size, std::size_t(64) - _used);
      std::memcpy(_buf + _used, p, take);
      _used += take;
      p += take;
      size -= take;
      if (_used == 64) {
         block(_buf);
         _used = 0;
      }
   }
}

void Sha1::block(const std::uint8_t* p)
{
   std::uint32_t w[80];
   for (int i = 0; i < 16; ++i) w[i] = load_be32(p + 4 * i);
   for (int i = 16; i < 80; ++i)
      w[i] = rol32(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
   std::uint32_t a = _h[0], b = _h[1], c = _h[2], d = _h[3], e = _h[4];
   for (int i = 0; i < 80; ++i) {
      std::uint32_t f, k;
      if (i < 20) { f = (b & c) | (~b & d); k = 0x5a827999; }
      else if (i < 40) { f = b ^ c ^ d; k = 0x6ed9eba1; }
      else if (i < 60) { f = (b & c) | (b & d) | (c & d); k = 0x8f1bbcdc; }
      else { f = b ^ c ^ d; k = 0xca62c1d6; }
      const std::uint32_t temp = rol32(a, 5) + f + e + k + w[i];
      e = d; d = c; c = rol32(b, 30); b = a; a = temp;
   }
   _h[0] += a; _h[1] += b; _h[2] += c; _h[3] += d; _h[4] += e;
}

std::array<std::uint8_t, 20> Sha1::finish()
{
   struct Access : Sha1 {
      static void run(Sha1& m)
      {
         const std::uint64_t bits = m._size * 8;
         m._buf[m._used++] = 0x80;
         if (m._used > 56) {
            while (m._used < 64) m._buf[m._used++] = 0;
            m.block(m._buf);
            m._used = 0;
         }
         while (m._used < 56) m._buf[m._used++] = 0;
         for (int i = 0; i < 8; ++i) m._buf[56 + i] = std::uint8_t(bits >> (56 - 8 * i));
         m.block(m._buf);
      }
   };
   Access::run(*this);
   std::array<std::uint8_t, 20> out{};
   for (int i = 0; i < 5; ++i) store_be32(out.data() + 4 * i, _h[i]);
   return out;
}

std::string Sha1::hex_finish()
{
   const auto digest = finish();
   return hex(std::span<const std::uint8_t>(digest));
}

// ------------------------------------------------------------------ SHA-256

Sha256::Sha256()
{
   _h[0] = 0x6a09e667; _h[1] = 0xbb67ae85; _h[2] = 0x3c6ef372; _h[3] = 0xa54ff53a;
   _h[4] = 0x510e527f; _h[5] = 0x9b05688c; _h[6] = 0x1f83d9ab; _h[7] = 0x5be0cd19;
}

void Sha256::update(const void* data, std::size_t size)
{
   const auto* p = static_cast<const std::uint8_t*>(data);
   _size += size;
   while (size) {
      const std::size_t take = std::min(size, std::size_t(64) - _used);
      std::memcpy(_buf + _used, p, take);
      _used += take;
      p += take;
      size -= take;
      if (_used == 64) {
         block(_buf);
         _used = 0;
      }
   }
}

void Sha256::block(const std::uint8_t* p)
{
   static const std::uint32_t K[64] = {
      0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
      0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
      0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
      0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
      0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
      0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
      0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
      0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};
   std::uint32_t w[64];
   for (int i = 0; i < 16; ++i) w[i] = load_be32(p + 4 * i);
   for (int i = 16; i < 64; ++i) {
      const std::uint32_t s0 = ror32(w[i - 15], 7) ^ ror32(w[i - 15], 18) ^ (w[i - 15] >> 3);
      const std::uint32_t s1 = ror32(w[i - 2], 17) ^ ror32(w[i - 2], 19) ^ (w[i - 2] >> 10);
      w[i] = w[i - 16] + s0 + w[i - 7] + s1;
   }
   std::uint32_t a = _h[0], b = _h[1], c = _h[2], d = _h[3];
   std::uint32_t e = _h[4], f = _h[5], g = _h[6], h = _h[7];
   for (int i = 0; i < 64; ++i) {
      const std::uint32_t s1 = ror32(e, 6) ^ ror32(e, 11) ^ ror32(e, 25);
      const std::uint32_t ch = (e & f) ^ (~e & g);
      const std::uint32_t t1 = h + s1 + ch + K[i] + w[i];
      const std::uint32_t s0 = ror32(a, 2) ^ ror32(a, 13) ^ ror32(a, 22);
      const std::uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
      const std::uint32_t t2 = s0 + maj;
      h = g; g = f; f = e; e = d + t1;
      d = c; c = b; b = a; a = t1 + t2;
   }
   _h[0] += a; _h[1] += b; _h[2] += c; _h[3] += d;
   _h[4] += e; _h[5] += f; _h[6] += g; _h[7] += h;
}

std::array<std::uint8_t, 32> Sha256::finish()
{
   struct Access : Sha256 {
      static void run(Sha256& m)
      {
         const std::uint64_t bits = m._size * 8;
         m._buf[m._used++] = 0x80;
         if (m._used > 56) {
            while (m._used < 64) m._buf[m._used++] = 0;
            m.block(m._buf);
            m._used = 0;
         }
         while (m._used < 56) m._buf[m._used++] = 0;
         for (int i = 0; i < 8; ++i) m._buf[56 + i] = std::uint8_t(bits >> (56 - 8 * i));
         m.block(m._buf);
      }
   };
   Access::run(*this);
   std::array<std::uint8_t, 32> out{};
   for (int i = 0; i < 8; ++i) store_be32(out.data() + 4 * i, _h[i]);
   return out;
}

std::string Sha256::hex_finish()
{
   const auto digest = finish();
   return hex(std::span<const std::uint8_t>(digest));
}

std::array<std::uint8_t, 20> hmac_sha1(std::span<const std::uint8_t> key,
                                       std::span<const std::uint8_t> data)
{
   std::array<std::uint8_t, 64> block{};
   if (key.size() > 64) {
      Sha1 h;
      h.update(key);
      const auto d = h.finish();
      std::memcpy(block.data(), d.data(), d.size());
   } else {
      std::memcpy(block.data(), key.data(), key.size());
   }
   std::array<std::uint8_t, 64> ipad{}, opad{};
   for (int i = 0; i < 64; ++i) {
      ipad[i] = std::uint8_t(block[i] ^ 0x36);
      opad[i] = std::uint8_t(block[i] ^ 0x5c);
   }
   Sha1 inner;
   inner.update(ipad.data(), ipad.size());
   inner.update(data.data(), data.size());
   const auto inner_digest = inner.finish();
   Sha1 outer;
   outer.update(opad.data(), opad.size());
   outer.update(inner_digest.data(), inner_digest.size());
   return outer.finish();
}

std::array<std::uint8_t, 20> hmac_sha1(std::span<const std::uint8_t> key, const void* data, std::size_t size)
{
   return hmac_sha1(key, std::span<const std::uint8_t>(static_cast<const std::uint8_t*>(data), size));
}

std::array<std::uint8_t, 32> hmac_sha256(std::span<const std::uint8_t> key,
                                         std::span<const std::uint8_t> data)
{
   std::array<std::uint8_t, 64> block{};
   if (key.size() > 64) {
      Sha256 h;
      h.update(key);
      const auto d = h.finish();
      std::memcpy(block.data(), d.data(), d.size());
   } else {
      std::memcpy(block.data(), key.data(), key.size());
   }
   std::array<std::uint8_t, 64> ipad{}, opad{};
   for (int i = 0; i < 64; ++i) {
      ipad[i] = std::uint8_t(block[i] ^ 0x36);
      opad[i] = std::uint8_t(block[i] ^ 0x5c);
   }
   Sha256 inner;
   inner.update(ipad.data(), ipad.size());
   inner.update(data.data(), data.size());
   const auto inner_digest = inner.finish();
   Sha256 outer;
   outer.update(opad.data(), opad.size());
   outer.update(inner_digest.data(), inner_digest.size());
   return outer.finish();
}

} // namespace spike3::extract::hash
