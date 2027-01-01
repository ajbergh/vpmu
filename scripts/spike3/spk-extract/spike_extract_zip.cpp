#include "spike_extract_zip.hpp"

#include "zlib.h"

#include <algorithm>
#include <cstdio>
#include <stdexcept>
#include <string>
#include <vector>

namespace spike3::extract::image {

namespace {

void put16(std::vector<std::uint8_t>& out, std::uint16_t v)
{
   out.push_back(std::uint8_t(v));
   out.push_back(std::uint8_t(v >> 8));
}

void put32(std::vector<std::uint8_t>& out, std::uint32_t v)
{
   for (int i = 0; i < 4; ++i) out.push_back(std::uint8_t(v >> (8 * i)));
}

void put64(std::vector<std::uint8_t>& out, std::uint64_t v)
{
   for (int i = 0; i < 8; ++i) out.push_back(std::uint8_t(v >> (8 * i)));
}

bool fseek64(std::FILE* f, std::uint64_t pos)
{
#ifdef _WIN32
   return _fseeki64(f, static_cast<__int64>(pos), SEEK_SET) == 0;
#else
   return fseeko(f, static_cast<off_t>(pos), SEEK_SET) == 0;
#endif
}

} // namespace

Result write_stored_zip(const std::filesystem::path& target,
                        std::vector<ZipStreamEntry>& entries,
                        const std::function<void(double)>& progress)
{
   std::error_code dir_ec;
   std::filesystem::create_directories(target.parent_path(), dir_ec);
   const auto partial = std::filesystem::path(u8s(target) + ".partial");
#ifdef _WIN32
   std::FILE* out = _wfopen(partial.c_str(), L"w+b");
#else
   std::FILE* out = std::fopen(partial.c_str(), "w+b");
#endif
   if (!out) return Result::failure("cannot write " + u8s(partial));
   struct Close
   {
      std::FILE* f;
      ~Close() { if (f) std::fclose(f); }
   } close{out};

   std::uint64_t offset = 0;
   std::uint64_t total_bytes = 0, done_bytes = 0;
   for (const auto& e : entries) total_bytes += e.size;
   std::vector<std::vector<std::uint8_t>> central;
   auto write_bytes = [&](const void* data, std::size_t size) {
      if (size && std::fwrite(data, 1, size, out) != size)
         throw std::runtime_error("write failed for " + u8s(partial));
      offset += size;
   };
   for (auto& entry : entries) {
      const auto& name = entry.name;
      const std::uint64_t size = entry.size;
      const bool big_size = size >= 0xffffffffull;
      const bool big_offset = offset >= 0xffffffffull;
      const bool need_zip64 = big_size || big_offset;
      const std::uint64_t local_offset = offset;
      std::vector<std::uint8_t> header;
      put32(header, 0x04034b50);
      put16(header, need_zip64 ? 45 : 10);
      put16(header, 0);
      put16(header, 0);
      put16(header, 0);
      put16(header, 0x21);
      put32(header, 0);
      put32(header, big_size ? 0xffffffffu : static_cast<std::uint32_t>(size));
      put32(header, big_size ? 0xffffffffu : static_cast<std::uint32_t>(size));
      put16(header, static_cast<std::uint16_t>(name.size()));
      put16(header, big_size ? 20 : 0);
      header.insert(header.end(), name.begin(), name.end());
      if (big_size) {
         put16(header, 0x0001);
         put16(header, 16);
         put64(header, size);
         put64(header, size);
      }
      write_bytes(header.data(), header.size());
      std::uint32_t crc = 0;
      if (entry.read) {
         std::uint64_t got = 0;
         entry.read([&](const std::uint8_t* data, std::size_t count) {
            if (!count) return;
            if (std::fwrite(data, 1, count, out) != count)
               throw std::runtime_error("write failed for " + u8s(partial));
            crc = static_cast<std::uint32_t>(crc32(crc, data, static_cast<uInt>(count)));
            offset += count;
            got += count;
            done_bytes += count;
            if (progress) progress(total_bytes ? double(done_bytes) / double(total_bytes) : 1.0);
         });
         if (got != size)
            throw std::runtime_error("short entry while writing " + u8s(partial));
      }
      if (!fseek64(out, local_offset + 14)) throw std::runtime_error("seek failed");
      std::uint8_t crc_bytes[4] = {std::uint8_t(crc), std::uint8_t(crc >> 8),
                                   std::uint8_t(crc >> 16), std::uint8_t(crc >> 24)};
      if (std::fwrite(crc_bytes, 1, 4, out) != 4) throw std::runtime_error("patch failed");
      if (big_size) {
         if (!fseek64(out, local_offset + 30 + name.size() + 4)) throw std::runtime_error("seek failed");
         std::vector<std::uint8_t> sizes;
         put64(sizes, size);
         put64(sizes, size);
         if (std::fwrite(sizes.data(), 1, sizes.size(), out) != sizes.size()) throw std::runtime_error("patch failed");
      }
      fseek64(out, offset);

      std::vector<std::uint8_t> ch;
      put32(ch, 0x02014b50);
      put16(ch, 45);
      put16(ch, need_zip64 ? 45 : 20);
      put16(ch, 0);
      put16(ch, 0);
      put16(ch, 0);
      put16(ch, 0x21);
      put32(ch, crc);
      put32(ch, big_size ? 0xffffffffu : static_cast<std::uint32_t>(size));
      put32(ch, big_size ? 0xffffffffu : static_cast<std::uint32_t>(size));
      put16(ch, static_cast<std::uint16_t>(name.size()));
      std::vector<std::uint8_t> extra;
      if (big_size) {
         put16(extra, 0x0001);
         put16(extra, big_offset ? 24 : 16);
         put64(extra, size);
         put64(extra, size);
      }
      if (big_offset) {
         if (big_size) put64(extra, local_offset);
         else {
            put16(extra, 0x0001);
            put16(extra, 8);
            put64(extra, local_offset);
         }
      }
      put16(ch, static_cast<std::uint16_t>(extra.size()));
      put16(ch, 0);
      put16(ch, 0);
      put16(ch, 0);
      put32(ch, 0);
      put32(ch, big_offset ? 0xffffffffu : static_cast<std::uint32_t>(local_offset));
      ch.insert(ch.end(), name.begin(), name.end());
      ch.insert(ch.end(), extra.begin(), extra.end());
      central.push_back(std::move(ch));
   }
   const std::uint64_t central_offset = offset;
   std::uint64_t central_size = 0;
   for (const auto& c : central) {
      write_bytes(c.data(), c.size());
      central_size += c.size();
   }
   const bool zip64 = central_offset >= 0xffffffffull || central_size >= 0xffffffffull ||
      central.size() >= 0xffff;
   if (zip64) {
      std::vector<std::uint8_t> end64;
      put32(end64, 0x06064b50);
      put64(end64, 44);
      put16(end64, 45);
      put16(end64, 45);
      put32(end64, 0);
      put32(end64, 0);
      put64(end64, central.size());
      put64(end64, central.size());
      put64(end64, central_size);
      put64(end64, central_offset);
      const auto end64_at = offset;
      write_bytes(end64.data(), end64.size());
      std::vector<std::uint8_t> loc;
      put32(loc, 0x07064b50);
      put32(loc, 0);
      put64(loc, end64_at);
      put32(loc, 1);
      write_bytes(loc.data(), loc.size());
   }
   std::vector<std::uint8_t> end;
   put32(end, 0x06054b50);
   put16(end, 0);
   put16(end, 0);
   put16(end, zip64 ? 0xffff : static_cast<std::uint16_t>(central.size()));
   put16(end, zip64 ? 0xffff : static_cast<std::uint16_t>(central.size()));
   put32(end, zip64 ? 0xffffffffu : static_cast<std::uint32_t>(central_size));
   put32(end, zip64 ? 0xffffffffu : static_cast<std::uint32_t>(central_offset));
   put16(end, 0);
   write_bytes(end.data(), end.size());
   if (std::fclose(out) != 0) {
      close.f = nullptr;
      return Result::failure("closing " + u8s(partial) + " failed");
   }
   close.f = nullptr;
   std::error_code ec;
   std::filesystem::remove(target, ec);
   std::filesystem::rename(partial, target, ec);
   if (ec) {
      std::filesystem::remove(partial, ec);
      return Result::failure("cannot move ROM set into place");
   }
   return Result::success();
}

} // namespace spike3::extract::image
