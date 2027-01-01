#include "spike_extract_crypto.hpp"

#include "spike_extract_hash.hpp"

#include "nlohmann/json.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <fstream>
#include <string>
#include <thread>
#include <utility>

namespace spike3::extract::crypto {

namespace {

constexpr std::uint8_t kSbox[256] = {
   0x63, 0x7c, 0x77, 0x7b, 0xf2, 0x6b, 0x6f, 0xc5, 0x30, 0x01, 0x67, 0x2b, 0xfe, 0xd7, 0xab, 0x76,
   0xca, 0x82, 0xc9, 0x7d, 0xfa, 0x59, 0x47, 0xf0, 0xad, 0xd4, 0xa2, 0xaf, 0x9c, 0xa4, 0x72, 0xc0,
   0xb7, 0xfd, 0x93, 0x26, 0x36, 0x3f, 0xf7, 0xcc, 0x34, 0xa5, 0xe5, 0xf1, 0x71, 0xd8, 0x31, 0x15,
   0x04, 0xc7, 0x23, 0xc3, 0x18, 0x96, 0x05, 0x9a, 0x07, 0x12, 0x80, 0xe2, 0xeb, 0x27, 0xb2, 0x75,
   0x09, 0x83, 0x2c, 0x1a, 0x1b, 0x6e, 0x5a, 0xa0, 0x52, 0x3b, 0xd6, 0xb3, 0x29, 0xe3, 0x2f, 0x84,
   0x53, 0xd1, 0x00, 0xed, 0x20, 0xfc, 0xb1, 0x5b, 0x6a, 0xcb, 0xbe, 0x39, 0x4a, 0x4c, 0x58, 0xcf,
   0xd0, 0xef, 0xaa, 0xfb, 0x43, 0x4d, 0x33, 0x85, 0x45, 0xf9, 0x02, 0x7f, 0x50, 0x3c, 0x9f, 0xa8,
   0x51, 0xa3, 0x40, 0x8f, 0x92, 0x9d, 0x38, 0xf5, 0xbc, 0xb6, 0xda, 0x21, 0x10, 0xff, 0xf3, 0xd2,
   0xcd, 0x0c, 0x13, 0xec, 0x5f, 0x97, 0x44, 0x17, 0xc4, 0xa7, 0x7e, 0x3d, 0x64, 0x5d, 0x19, 0x73,
   0x60, 0x81, 0x4f, 0xdc, 0x22, 0x2a, 0x90, 0x88, 0x46, 0xee, 0xb8, 0x14, 0xde, 0x5e, 0x0b, 0xdb,
   0xe0, 0x32, 0x3a, 0x0a, 0x49, 0x06, 0x24, 0x5c, 0xc2, 0xd3, 0xac, 0x62, 0x91, 0x95, 0xe4, 0x79,
   0xe7, 0xc8, 0x37, 0x6d, 0x8d, 0xd5, 0x4e, 0xa9, 0x6c, 0x56, 0xf4, 0xea, 0x65, 0x7a, 0xae, 0x08,
   0xba, 0x78, 0x25, 0x2e, 0x1c, 0xa6, 0xb4, 0xc6, 0xe8, 0xdd, 0x74, 0x1f, 0x4b, 0xbd, 0x8b, 0x8a,
   0x70, 0x3e, 0xb5, 0x66, 0x48, 0x03, 0xf6, 0x0e, 0x61, 0x35, 0x57, 0xb9, 0x86, 0xc1, 0x1d, 0x9e,
   0xe1, 0xf8, 0x98, 0x11, 0x69, 0xd9, 0x8e, 0x94, 0x9b, 0x1e, 0x87, 0xe9, 0xce, 0x55, 0x28, 0xdf,
   0x8c, 0xa1, 0x89, 0x0d, 0xbf, 0xe6, 0x42, 0x68, 0x41, 0x99, 0x2d, 0x0f, 0xb0, 0x54, 0xbb, 0x16};

constexpr std::uint8_t kInvSbox[256] = {
   0x52, 0x09, 0x6a, 0xd5, 0x30, 0x36, 0xa5, 0x38, 0xbf, 0x40, 0xa3, 0x9e, 0x81, 0xf3, 0xd7, 0xfb,
   0x7c, 0xe3, 0x39, 0x82, 0x9b, 0x2f, 0xff, 0x87, 0x34, 0x8e, 0x43, 0x44, 0xc4, 0xde, 0xe9, 0xcb,
   0x54, 0x7b, 0x94, 0x32, 0xa6, 0xc2, 0x23, 0x3d, 0xee, 0x4c, 0x95, 0x0b, 0x42, 0xfa, 0xc3, 0x4e,
   0x08, 0x2e, 0xa1, 0x66, 0x28, 0xd9, 0x24, 0xb2, 0x76, 0x5b, 0xa2, 0x49, 0x6d, 0x8b, 0xd1, 0x25,
   0x72, 0xf8, 0xf6, 0x64, 0x86, 0x68, 0x98, 0x16, 0xd4, 0xa4, 0x5c, 0xcc, 0x5d, 0x65, 0xb6, 0x92,
   0x6c, 0x70, 0x48, 0x50, 0xfd, 0xed, 0xb9, 0xda, 0x5e, 0x15, 0x46, 0x57, 0xa7, 0x8d, 0x9d, 0x84,
   0x90, 0xd8, 0xab, 0x00, 0x8c, 0xbc, 0xd3, 0x0a, 0xf7, 0xe4, 0x58, 0x05, 0xb8, 0xb3, 0x45, 0x06,
   0xd0, 0x2c, 0x1e, 0x8f, 0xca, 0x3f, 0x0f, 0x02, 0xc1, 0xaf, 0xbd, 0x03, 0x01, 0x13, 0x8a, 0x6b,
   0x3a, 0x91, 0x11, 0x41, 0x4f, 0x67, 0xdc, 0xea, 0x97, 0xf2, 0xcf, 0xce, 0xf0, 0xb4, 0xe6, 0x73,
   0x96, 0xac, 0x74, 0x22, 0xe7, 0xad, 0x35, 0x85, 0xe2, 0xf9, 0x37, 0xe8, 0x1c, 0x75, 0xdf, 0x6e,
   0x47, 0xf1, 0x1a, 0x71, 0x1d, 0x29, 0xc5, 0x89, 0x6f, 0xb7, 0x62, 0x0e, 0xaa, 0x18, 0xbe, 0x1b,
   0xfc, 0x56, 0x3e, 0x4b, 0xc6, 0xd2, 0x79, 0x20, 0x9a, 0xdb, 0xc0, 0xfe, 0x78, 0xcd, 0x5a, 0xf4,
   0x1f, 0xdd, 0xa8, 0x33, 0x88, 0x07, 0xc7, 0x31, 0xb1, 0x12, 0x10, 0x59, 0x27, 0x80, 0xec, 0x5f,
   0x60, 0x51, 0x7f, 0xa9, 0x19, 0xb5, 0x4a, 0x0d, 0x2d, 0xe5, 0x7a, 0x9f, 0x93, 0xc9, 0x9c, 0xef,
   0xa0, 0xe0, 0x3b, 0x4d, 0xae, 0x2a, 0xf5, 0xb0, 0xc8, 0xeb, 0xbb, 0x3c, 0x83, 0x53, 0x99, 0x61,
   0x17, 0x2b, 0x04, 0x7e, 0xba, 0x77, 0xd6, 0x26, 0xe1, 0x69, 0x14, 0x63, 0x55, 0x21, 0x0c, 0x7d};

inline std::uint8_t gmul(std::uint8_t a, std::uint8_t b)
{
   std::uint8_t p = 0;
   while (b) {
      if (b & 1) p ^= a;
      const bool hi = (a & 0x80) != 0;
      a = std::uint8_t(a << 1);
      if (hi) a ^= 0x1b;
      b >>= 1;
   }
   return p;
}

struct AesMixTables {
   std::uint8_t m2[256], m3[256], m9[256], m11[256], m13[256], m14[256];
   AesMixTables()
   {
      for (int i = 0; i < 256; ++i) {
         const auto v = static_cast<std::uint8_t>(i);
         m2[i] = gmul(v, 2);
         m3[i] = gmul(v, 3);
         m9[i] = gmul(v, 9);
         m11[i] = gmul(v, 11);
         m13[i] = gmul(v, 13);
         m14[i] = gmul(v, 14);
      }
   }
};

const AesMixTables& mix_tables()
{
   static const AesMixTables tables;
   return tables;
}

class Aes {
public:
   explicit Aes(std::span<const std::uint8_t> key)
   {
      if (key.size() != 16 && key.size() != 24 && key.size() != 32)
         return;
      _nr = 10 + static_cast<int>(key.size() / 8 - 2);
      _valid = true;
      const int nk = static_cast<int>(key.size() / 4);
      const int total = 4 * (_nr + 1);
      std::uint8_t rcon = 1;
      for (int i = 0; i < nk; ++i)
         for (int j = 0; j < 4; ++j)
            _rk[i * 4 + j] = key[i * 4 + j];
      for (int i = nk; i < total; ++i) {
         std::uint8_t t[4] = {_rk[(i - 1) * 4], _rk[(i - 1) * 4 + 1],
                              _rk[(i - 1) * 4 + 2], _rk[(i - 1) * 4 + 3]};
         if (i % nk == 0) {
            const std::uint8_t u = t[0];
            t[0] = std::uint8_t(kSbox[t[1]] ^ rcon);
            t[1] = kSbox[t[2]];
            t[2] = kSbox[t[3]];
            t[3] = kSbox[u];
            rcon = gmul(rcon, 2);
         } else if (nk > 6 && i % nk == 4) {
            t[0] = kSbox[t[0]]; t[1] = kSbox[t[1]]; t[2] = kSbox[t[2]]; t[3] = kSbox[t[3]];
         }
         for (int j = 0; j < 4; ++j)
            _rk[i * 4 + j] = std::uint8_t(_rk[(i - nk) * 4 + j] ^ t[j]);
      }
   }

   bool valid() const { return _valid; }

   void encrypt(const std::uint8_t in[16], std::uint8_t out[16]) const
   {
      std::uint8_t s[16];
      std::memcpy(s, in, 16);
      add_round_key(s, 0);
      for (int round = 1; round < _nr; ++round) {
         sub_shift(s);
         mix_columns(s);
         add_round_key(s, round);
      }
      sub_shift(s);
      add_round_key(s, _nr);
      std::memcpy(out, s, 16);
   }

   void decrypt(const std::uint8_t in[16], std::uint8_t out[16]) const
   {
      std::uint8_t s[16];
      std::memcpy(s, in, 16);
      add_round_key(s, _nr);
      for (int round = _nr - 1; round > 0; --round) {
         inv_shift(s);
         inv_sub(s);
         add_round_key(s, round);
         inv_mix_columns(s);
      }
      inv_shift(s);
      inv_sub(s);
      add_round_key(s, 0);
      std::memcpy(out, s, 16);
   }

private:
   void add_round_key(std::uint8_t s[16], int round) const
   {
      for (int i = 0; i < 16; ++i)
         s[i] ^= _rk[round * 16 + i];
   }

   static void sub_shift(std::uint8_t s[16])
   {
      std::uint8_t t[16];
      for (int r = 0; r < 4; ++r)
         for (int c = 0; c < 4; ++c)
            t[r + 4 * c] = kSbox[s[r + 4 * ((c + r) % 4)]];
      std::memcpy(s, t, 16);
   }

   static void inv_shift(std::uint8_t s[16])
   {
      std::uint8_t t[16];
      for (int r = 0; r < 4; ++r)
         for (int c = 0; c < 4; ++c)
            t[r + 4 * c] = s[r + 4 * ((c + 4 - r) % 4)];
      std::memcpy(s, t, 16);
   }

   static void inv_sub(std::uint8_t s[16])
   {
      for (int i = 0; i < 16; ++i) s[i] = kInvSbox[s[i]];
   }

   static void mix_columns(std::uint8_t s[16])
   {
      const auto& t = mix_tables();
      for (int c = 0; c < 4; ++c) {
         std::uint8_t* p = s + 4 * c;
         const std::uint8_t a0 = p[0], a1 = p[1], a2 = p[2], a3 = p[3];
         p[0] = std::uint8_t(t.m2[a0] ^ t.m3[a1] ^ a2 ^ a3);
         p[1] = std::uint8_t(a0 ^ t.m2[a1] ^ t.m3[a2] ^ a3);
         p[2] = std::uint8_t(a0 ^ a1 ^ t.m2[a2] ^ t.m3[a3]);
         p[3] = std::uint8_t(t.m3[a0] ^ a1 ^ a2 ^ t.m2[a3]);
      }
   }

   static void inv_mix_columns(std::uint8_t s[16])
   {
      const auto& t = mix_tables();
      for (int c = 0; c < 4; ++c) {
         std::uint8_t* p = s + 4 * c;
         const std::uint8_t a0 = p[0], a1 = p[1], a2 = p[2], a3 = p[3];
         p[0] = std::uint8_t(t.m14[a0] ^ t.m11[a1] ^ t.m13[a2] ^ t.m9[a3]);
         p[1] = std::uint8_t(t.m9[a0] ^ t.m14[a1] ^ t.m11[a2] ^ t.m13[a3]);
         p[2] = std::uint8_t(t.m13[a0] ^ t.m9[a1] ^ t.m14[a2] ^ t.m11[a3]);
         p[3] = std::uint8_t(t.m11[a0] ^ t.m13[a1] ^ t.m9[a2] ^ t.m14[a3]);
      }
   }

   std::uint8_t _rk[240] = {};
   int _nr = 0;
   bool _valid = false;
};

void xts_tweak_update(std::uint8_t t[16])
{
   std::uint8_t carry = 0;
   for (int i = 0; i < 16; ++i) {
      const std::uint8_t next = std::uint8_t(t[i] >> 7);
      t[i] = std::uint8_t((t[i] << 1) | carry);
      carry = next;
   }
   if (carry) t[0] ^= 0x87;
}

std::uint64_t load_be64(const std::uint8_t* p)
{
   std::uint64_t v = 0;
   for (int i = 0; i < 8; ++i) v = (v << 8) | p[i];
   return v;
}

std::vector<std::uint8_t> base64_decode(const std::string& text)
{
   static const int8_t table[256] = {
      -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1, -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
      -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,62,-1,-1,-1,63, 52,53,54,55,56,57,58,59,60,61,-1,-1,-1,-1,-1,-1,
      -1, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9,10,11,12,13,14, 15,16,17,18,19,20,21,22,23,24,25,-1,-1,-1,-1,-1,
      -1,26,27,28,29,30,31,32,33,34,35,36,37,38,39,40, 41,42,43,44,45,46,47,48,49,50,51,-1,-1,-1,-1,-1,
      -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1, -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
      -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1, -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
      -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1, -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
      -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1, -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1};
   std::vector<std::uint8_t> out;
   int value = 0, bits = -8;
   for (unsigned char c : text) {
      if (c == '=') break;
      const int v = table[c];
      if (v < 0) continue;
      value = (value << 6) | v;
      bits += 6;
      if (bits >= 0) {
         out.push_back(std::uint8_t((value >> bits) & 0xff));
         bits -= 8;
      }
   }
   return out;
}

Result af_merge(std::span<const std::uint8_t> data, std::size_t keysize,
                std::size_t stripes, std::vector<std::uint8_t>& out)
{
   if (data.size() < keysize * stripes)
      return Result::failure("LUKS2 keyslot area is truncated");
   std::vector<std::uint8_t> diff(keysize, 0);
   for (std::size_t i = 0; i + 1 < stripes; ++i) {
      std::vector<std::uint8_t> blk(keysize);
      for (std::size_t j = 0; j < keysize; ++j)
         blk[j] = std::uint8_t(diff[j] ^ data[i * keysize + j]);
      std::vector<std::uint8_t> diffused(keysize);
      const std::size_t full = keysize / 32;
      const std::size_t rem = keysize % 32;
      for (std::size_t n = 0; n < full; ++n) {
         std::uint8_t input[36];
         input[0] = std::uint8_t(n >> 24);
         input[1] = std::uint8_t(n >> 16);
         input[2] = std::uint8_t(n >> 8);
         input[3] = std::uint8_t(n);
         std::memcpy(input + 4, blk.data() + n * 32, 32);
         hash::Sha256 h;
         h.update(input, 36);
         const auto digest = h.finish();
         std::memcpy(diffused.data() + n * 32, digest.data(), 32);
      }
      if (rem) {
         std::uint8_t input[4 + 32];
         input[0] = std::uint8_t(full >> 24);
         input[1] = std::uint8_t(full >> 16);
         input[2] = std::uint8_t(full >> 8);
         input[3] = std::uint8_t(full);
         std::memcpy(input + 4, blk.data() + full * 32, rem);
         hash::Sha256 h;
         h.update(input, 4 + rem);
         const auto digest = h.finish();
         std::memcpy(diffused.data() + full * 32, digest.data(), rem);
      }
      diff = std::move(diffused);
   }
   out.resize(keysize);
   for (std::size_t j = 0; j < keysize; ++j)
      out[j] = std::uint8_t(diff[j] ^ data[(stripes - 1) * keysize + j]);
   return Result::success();
}

Result pbkdf2_sha256(std::span<const std::uint8_t> password,
                     std::span<const std::uint8_t> salt,
                     std::uint32_t iterations,
                     std::size_t key_size,
                     std::vector<std::uint8_t>& out)
{
   if (!iterations || !key_size)
      return Result::failure("LUKS2 PBKDF2 has invalid parameters");
   out.assign(key_size, 0);
   std::vector<std::uint8_t> block(salt.begin(), salt.end());
   block.resize(salt.size() + 4);
   const std::size_t blocks = (key_size + 31) / 32;
   for (std::size_t n = 0; n < blocks; ++n) {
      block[salt.size()] = std::uint8_t((n + 1) >> 24);
      block[salt.size() + 1] = std::uint8_t((n + 1) >> 16);
      block[salt.size() + 2] = std::uint8_t((n + 1) >> 8);
      block[salt.size() + 3] = std::uint8_t(n + 1);
      auto u = hash::hmac_sha256(password, block);
      auto t = u;
      for (std::uint32_t i = 1; i < iterations; ++i) {
         u = hash::hmac_sha256(password, std::span<const std::uint8_t>(u));
         for (int j = 0; j < 32; ++j) t[j] ^= u[j];
      }
      const std::size_t offset = n * 32;
      const std::size_t take = std::min<std::size_t>(32, key_size - offset);
      std::memcpy(out.data() + offset, t.data(), take);
   }
   return Result::success();
}

} // namespace

Result aes_xts_decrypt(std::span<const std::uint8_t> key,
                       std::uint64_t sector0,
                       std::span<const std::uint8_t> input,
                       std::vector<std::uint8_t>& output,
                       std::uint32_t sector_size)
{
   if (key.size() != 32 && key.size() != 64)
      return Result::failure("AES-XTS needs a 32- or 64-byte key");
   if (!sector_size || sector_size % 16)
      return Result::failure("AES-XTS has an invalid sector size");
   if (input.size() % sector_size)
      return Result::failure("AES-XTS input is not a whole number of sectors");
   const std::size_t half = key.size() / 2;
   Aes data_aes(key.subspan(0, half));
   Aes tweak_aes(key.subspan(half, half));
   if (!data_aes.valid() || !tweak_aes.valid())
      return Result::failure("AES-XTS key is invalid");
   output.resize(input.size());
   auto decrypt_range = [&](std::size_t begin, std::size_t end) {
      std::uint8_t tweak[16];
      for (std::size_t offset = begin; offset < end; offset += sector_size) {
         std::memset(tweak, 0, sizeof(tweak));
         const std::uint64_t sector = sector0 + offset / sector_size;
         for (int i = 0; i < 8; ++i)
            tweak[i] = std::uint8_t(sector >> (8 * i));
         tweak_aes.encrypt(tweak, tweak);
         for (std::size_t at = 0; at < sector_size; at += 16) {
            std::uint8_t block[16];
            for (int i = 0; i < 16; ++i)
               block[i] = std::uint8_t(input[offset + at + i] ^ tweak[i]);
            std::uint8_t plain[16];
            data_aes.decrypt(block, plain);
            for (int i = 0; i < 16; ++i)
               output[offset + at + i] = std::uint8_t(plain[i] ^ tweak[i]);
            xts_tweak_update(tweak);
         }
      }
   };
   const std::size_t sectors = input.size() / sector_size;
   const unsigned cores = std::max(1u, std::thread::hardware_concurrency());
   const std::size_t workers = input.size() >= (1u << 20) && sectors > 1
      ? std::min<std::size_t>(sectors, std::min<unsigned>(cores, 8))
      : 1;
   if (workers <= 1) {
      decrypt_range(0, input.size());
   } else {
      std::vector<std::thread> threads;
      threads.reserve(workers);
      for (std::size_t w = 0; w < workers; ++w) {
         const std::size_t first = sectors * w / workers;
         const std::size_t last = sectors * (w + 1) / workers;
         threads.emplace_back(decrypt_range, first * sector_size, last * sector_size);
      }
      for (auto& thread : threads) thread.join();
   }
   return Result::success();
}

Result pbkdf2_hmac_sha256(std::span<const std::uint8_t> password,
                          std::span<const std::uint8_t> salt,
                          std::uint32_t iterations,
                          std::size_t key_size,
                          std::vector<std::uint8_t>& output)
{
   return pbkdf2_sha256(password, salt, iterations, key_size, output);
}

std::uint64_t json_u64(const nlohmann::json& j)
{
   if (j.is_string()) return std::stoull(j.get<std::string>());
   if (j.is_number_unsigned()) return j.get<std::uint64_t>();
   if (j.is_number_integer()) return static_cast<std::uint64_t>(j.get<std::int64_t>());
   throw std::runtime_error("LUKS2 numeric field has an invalid type");
}

Result luks2_unlock(Reader& base,
                    std::uint64_t partition_offset,
                    std::span<const std::uint8_t> keyfile,
                    Luks2Unlock& unlocked)
{
   const auto binhdr = base.pread(partition_offset, 4096);
   if (binhdr.size() < 4096 || std::memcmp(binhdr.data(), "LUKS\xba\xbe", 6) != 0 ||
       binhdr[6] != 0 || binhdr[7] != 2)
      return Result::failure("not a LUKS2 partition");
   const std::uint64_t hdr_size = load_be64(binhdr.data() + 8);
   if (hdr_size < 4096 || hdr_size > (256u << 20))
      return Result::failure("LUKS2 header size is invalid");
   const auto json_area = base.pread(partition_offset + 4096, static_cast<std::size_t>(hdr_size - 4096));
   const auto zero = std::find(json_area.begin(), json_area.end(), std::uint8_t(0));
   const std::string text(json_area.begin(), zero);
   nlohmann::json meta;
   try {
      meta = nlohmann::json::parse(text);
   } catch (const std::exception& e) {
      return Result::failure(std::string("LUKS2 metadata is not valid JSON: ") + e.what());
   }
   if (!meta.contains("segments") || !meta["segments"].contains("0") ||
       !meta.contains("digests") || !meta["digests"].contains("0"))
      return Result::failure("LUKS2 metadata has no segment or digest");
   const auto& seg = meta["segments"]["0"];
   const auto& digest = meta["digests"]["0"];
   const std::uint64_t segment_offset = partition_offset + json_u64(seg.at("offset"));
   const std::uint32_t sector_size = seg.value("sector_size", std::uint32_t(512));
   const auto want = base64_decode(digest.value("digest", std::string()));
   if (want.empty())
      return Result::failure("LUKS2 digest is missing");
   const auto digest_salt = base64_decode(digest.value("salt", std::string()));
   const std::string digest_hash = digest.value("hash", std::string("sha256"));
   if (digest_hash != "sha256")
      return Result::failure("LUKS2 digest hash is not SHA-256");

   if (!meta.contains("keyslots"))
      return Result::failure("LUKS2 metadata has no keyslots");
   for (const auto& [slot_name, ks] : meta["keyslots"].items()) {
      if (ks.value("type", std::string()) != "luks2")
         continue;
      if (!ks.contains("kdf") || !ks.contains("af") || !ks.contains("area"))
         continue;
      const std::size_t keysize = ks.value("key_size", std::size_t(0));
      const std::size_t stripes = ks["af"].value("stripes", std::size_t(0));
      const std::string kdf_hash = ks["kdf"].value("hash", std::string());
      if (kdf_hash != "sha256" || !keysize || !stripes)
         continue;
      const auto kdf_salt = base64_decode(ks["kdf"].value("salt", std::string()));
      const std::uint32_t iterations = ks["kdf"].value("iterations", std::uint32_t(0));
      std::vector<std::uint8_t> area_key;
      if (!pbkdf2_sha256(keyfile, kdf_salt, iterations, keysize, area_key))
         continue;
      const std::size_t af_len = keysize * stripes;
      const std::size_t padded = af_len + ((512 - af_len % 512) % 512);
      const auto area = base.pread(partition_offset + json_u64(ks["area"].at("offset")), padded);
      if (area.size() < padded)
         continue;
      std::vector<std::uint8_t> plain;
      if (!aes_xts_decrypt(area_key, 0, area, plain, 512))
         continue;
      std::vector<std::uint8_t> candidate;
      if (!af_merge(std::span<const std::uint8_t>(plain.data(), af_len), keysize, stripes, candidate))
         continue;
      std::vector<std::uint8_t> check;
      if (!pbkdf2_sha256(candidate, digest_salt, digest.value("iterations", std::uint32_t(0)),
                         want.size(), check))
         continue;
      if (check == want) {
         unlocked.segment_offset = segment_offset;
         unlocked.master_key = std::move(candidate);
         unlocked.sector_size = sector_size;
         return Result::success();
      }
   }
   return Result::failure("LUKS2 no keyslot accepted the key");
}

Result unlock_luks2_file(const std::filesystem::path& image,
                         std::uint64_t partition_offset,
                         const std::filesystem::path& key_file,
                         Luks2Unlock& unlocked)
{
   (void)image;
   (void)partition_offset;
   (void)key_file;
   (void)unlocked;
   return Result::failure("spike_extract: use luks2_unlock with a file reader");
}

Luks2Reader::Luks2Reader(std::shared_ptr<Reader> base, std::uint64_t segment_offset,
                         std::vector<std::uint8_t> master_key, std::uint32_t sector_size)
   : _base(std::move(base)), _segment(segment_offset), _key(std::move(master_key)), _sector(sector_size ? sector_size : 512)
{
}

std::vector<std::uint8_t> Luks2Reader::pread(std::uint64_t pos, std::size_t size)
{
   if (!_base || !size) return {};
   const std::uint64_t s0 = pos / _sector;
   const std::uint64_t s1 = (pos + size + _sector - 1) / _sector;
   const auto ct = _base->pread(_segment + s0 * _sector,
                                static_cast<std::size_t>((s1 - s0) * _sector));
   std::vector<std::uint8_t> pt;
   if (!aes_xts_decrypt(_key, s0, ct, pt, _sector))
      return {};
   const std::size_t offset = static_cast<std::size_t>(pos - s0 * _sector);
   if (offset >= pt.size()) return {};
   const std::size_t take = std::min<size_t>(size, pt.size() - offset);
   return std::vector<std::uint8_t>(pt.begin() + offset, pt.begin() + offset + take);
}

} // namespace spike3::extract::crypto
