#include "spike_extract_import.hpp"

#include "spike_extract_filesystem.hpp"
#include "spike_extract_hash.hpp"
#include "spike_extract_win.hpp"

#include "zlib.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <fstream>
#include <iostream>
#include <map>
#include <regex>
#include <set>
#include <stdexcept>
#include <string>
#include <system_error>
#include <vector>

namespace spike3::extract::image {

namespace {

struct SetRecord {
   std::string name;
   std::string folder;
   std::string digest;
};

std::filesystem::path catalog_path()
{
   const auto relative = std::filesystem::path(__FILE__).parent_path().parent_path().parent_path() /
      "src" / "spike3" / "spike3_sets.inc";
   std::error_code ec;
   if (std::filesystem::is_regular_file(relative, ec)) return relative;
   auto cwd = std::filesystem::current_path(ec);
   for (int i = 0; i < 6 && !ec; ++i) {
      const auto candidate = cwd / "src" / "spike3" / "spike3_sets.inc";
      if (std::filesystem::is_regular_file(candidate, ec)) return candidate;
      if (cwd == cwd.root_path()) break;
      cwd = cwd.parent_path();
   }
   return relative;
}

std::vector<SetRecord> read_catalog()
{
   const auto path = catalog_path();
   std::ifstream in(path, std::ios::binary);
   if (!in) throw std::runtime_error("cannot read Spike 3 set catalog: " + u8s(path));
   static const std::regex re(
      R"re(^S3_SET\((\w+),\s*"[^"]*",\s*"[^"]*",\s*"([^"]+)",\s*"[^"]*",\s*"([a-f0-9]{64})")re");
   std::vector<SetRecord> records;
   for (std::string line; std::getline(in, line);) {
      std::smatch match;
      if (std::regex_search(line, match, re))
         records.push_back({match[1].str(), match[2].str(), match[3].str()});
   }
   return records;
}

std::string sha256_file(const std::filesystem::path& path)
{
   std::ifstream in(path, std::ios::binary);
   if (!in) throw std::runtime_error("cannot read " + u8s(path));
   hash::Sha256 digest;
   std::vector<char> buffer(1 << 20);
   while (in) {
      in.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
      const auto got = in.gcount();
      if (got > 0) digest.update(buffer.data(), static_cast<std::size_t>(got));
   }
   return digest.hex_finish();
}

std::vector<std::string> identify(const std::filesystem::path& root)
{
   const auto records = read_catalog();
   std::map<std::string, std::string> digests;
   std::vector<std::string> matches;
   for (const auto& record : records) {
      const auto game = root / "games" / std::filesystem::u8path(record.folder) / "game";
      std::error_code ec;
      if (!std::filesystem::is_regular_file(game, ec)) continue;
      auto it = digests.find(record.folder);
      if (it == digests.end())
         it = digests.emplace(record.folder, sha256_file(game)).first;
      if (it->second == record.digest) matches.push_back(record.name);
   }
   return matches;
}

struct Collected {
   std::vector<std::pair<std::string, std::filesystem::path>> files;
   std::vector<std::string> empty_dirs;
};

std::string lower_string(std::string value)
{
   std::transform(value.begin(), value.end(), value.begin(),
                  [](unsigned char c) { return char(std::tolower(c)); });
   return value;
}

Collected collect(const std::filesystem::path& root)
{
   Collected result;
   auto real_lower = [](const std::filesystem::path& path) {
      std::error_code ec;
      auto canonical = std::filesystem::weakly_canonical(path, ec);
      if (ec) canonical = std::filesystem::absolute(path, ec);
      return lower_string(u8s(canonical));
   };
   std::function<void(const std::filesystem::path&, const std::string&,
                      std::set<std::string>&)> walk;
   walk = [&](const std::filesystem::path& host, const std::string& rel,
              std::set<std::string>& ancestors) {
      std::error_code ec;
      std::vector<std::filesystem::directory_entry> entries;
      for (std::filesystem::directory_iterator it(host, std::filesystem::directory_options::skip_permission_denied, ec), end;
           !ec && it != end; it.increment(ec)) {
         entries.push_back(*it);
      }
      std::sort(entries.begin(), entries.end(), [](const auto& a, const auto& b) {
         return lower_string(u8s(a.path().filename())) < lower_string(u8s(b.path().filename()));
      });
      bool any = false;
      for (const auto& entry : entries) {
         const auto child = rel.empty() ? u8s(entry.path().filename())
                                        : rel + "/" + u8s(entry.path().filename());
         std::error_code sec;
         const auto status = entry.status(sec);
         if (sec) continue;
         if (std::filesystem::is_directory(status)) {
            const auto real = real_lower(entry.path());
            if (ancestors.count(real)) continue;
            ancestors.insert(real);
            walk(entry.path(), child, ancestors);
            ancestors.erase(real);
            any = true;
         } else if (std::filesystem::is_regular_file(status)) {
            result.files.emplace_back(child, entry.path());
            any = true;
         }
      }
      if (!any && !rel.empty()) result.empty_dirs.push_back(rel);
   };
   std::set<std::string> ancestors;
   ancestors.insert(real_lower(root));
   walk(root, "", ancestors);
   return result;
}

void put16(std::vector<std::uint8_t>& out, std::uint16_t value)
{
   out.push_back(std::uint8_t(value));
   out.push_back(std::uint8_t(value >> 8));
}

void put32(std::vector<std::uint8_t>& out, std::uint32_t value)
{
   for (int i = 0; i < 4; ++i) out.push_back(std::uint8_t(value >> (8 * i)));
}

void put64(std::vector<std::uint8_t>& out, std::uint64_t value)
{
   for (int i = 0; i < 8; ++i) out.push_back(std::uint8_t(value >> (8 * i)));
}

void dos_time_date(std::uint16_t& time, std::uint16_t& date)
{
   const auto now = std::time(nullptr);
   std::tm tm{};
#ifdef _WIN32
   localtime_s(&tm, &now);
#else
   localtime_r(&now, &tm);
#endif
   time = std::uint16_t((tm.tm_hour << 11) | (tm.tm_min << 5) | (tm.tm_sec / 2));
   date = std::uint16_t(((std::max(tm.tm_year + 1900 - 1980, 0)) << 9) | ((tm.tm_mon + 1) << 5) | tm.tm_mday);
}

bool fseek64(std::FILE* f, std::uint64_t pos)
{
#ifdef _WIN32
   return _fseeki64(f, static_cast<__int64>(pos), SEEK_SET) == 0;
#else
   return fseeko(f, static_cast<off_t>(pos), SEEK_SET) == 0;
#endif
}

void build_zip(const std::filesystem::path& dest, Collected& collected)
{
   const auto target = dest; // caller supplies final path
   const auto partial = std::filesystem::path(u8s(target) + ".partial");
#ifdef _WIN32
   std::FILE* out = _wfopen(partial.c_str(), L"w+b");
#else
   std::FILE* out = std::fopen(partial.c_str(), "w+b");
#endif
   if (!out) throw std::runtime_error("cannot write " + u8s(partial));
   struct Close
   {
      std::FILE* f;
      ~Close() { if (f) std::fclose(f); }
   } close{out};

   std::uint64_t offset = 0;
   struct CentralEntry
   {
      std::vector<std::uint8_t> central;
   };
   std::vector<std::vector<std::uint8_t>> central_entries;
   std::uint16_t dos_time = 0, dos_date = 0;
   dos_time_date(dos_time, dos_date);

   auto write_bytes = [&](const void* data, std::size_t size) {
      if (size && std::fwrite(data, 1, size, out) != size)
         throw std::runtime_error("write failed for " + u8s(partial));
      offset += size;
   };

   auto add_entry = [&](const std::string& name, const std::filesystem::path* host) {
      const std::uint64_t size = host ? std::filesystem::file_size(*host) : 0;
      const bool big_size = size >= 0xffffffffull;
      const bool big_offset = offset >= 0xffffffffull;
      const bool need_zip64 = big_size || big_offset;
      const std::uint64_t local_offset = offset;
      std::vector<std::uint8_t> header;
      header.reserve(64 + name.size());
      put32(header, 0x04034b50);
      put16(header, need_zip64 ? 45 : 20);
      put16(header, 0);
      put16(header, 0); // stored
      put16(header, dos_time);
      put16(header, dos_date);
      put32(header, 0); // crc patched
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

      std::uint32_t crc = crc32(0, nullptr, 0);
      if (host) {
         std::ifstream in(*host, std::ios::binary);
         if (!in) throw std::runtime_error("cannot read " + u8s(*host));
         std::vector<char> buffer(4 << 20);
         while (in) {
            in.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
            const auto got = in.gcount();
            if (got > 0) {
               crc = crc32(crc, reinterpret_cast<const Bytef*>(buffer.data()),
                           static_cast<uInt>(got));
               if (std::fwrite(buffer.data(), 1, static_cast<std::size_t>(got), out) !=
                   static_cast<std::size_t>(got))
                  throw std::runtime_error("write failed for " + u8s(partial));
               offset += static_cast<std::uint64_t>(got);
            }
         }
      }
      // Patch crc and ZIP64 local sizes.
      if (!fseek64(out, local_offset + 14)) throw std::runtime_error("seek failed");
      std::uint8_t crc_bytes[4] = {std::uint8_t(crc), std::uint8_t(crc >> 8),
                                   std::uint8_t(crc >> 16), std::uint8_t(crc >> 24)};
      if (std::fwrite(crc_bytes, 1, 4, out) != 4) throw std::runtime_error("patch failed");
      if (big_size) {
         const auto extra_at = local_offset + 30 + name.size() + 4;
         if (!fseek64(out, extra_at)) throw std::runtime_error("seek failed");
         std::vector<std::uint8_t> sizes;
         put64(sizes, size);
         put64(sizes, size);
         if (std::fwrite(sizes.data(), 1, sizes.size(), out) != sizes.size())
            throw std::runtime_error("patch failed");
      }
      fseek64(out, offset);

      std::vector<std::uint8_t> central;
      central.reserve(64 + name.size());
      put32(central, 0x02014b50);
      put16(central, 45);
      put16(central, need_zip64 ? 45 : 20);
      put16(central, 0);
      put16(central, 0);
      put16(central, dos_time);
      put16(central, dos_date);
      put32(central, crc);
      put32(central, big_size ? 0xffffffffu : static_cast<std::uint32_t>(size));
      put32(central, big_size ? 0xffffffffu : static_cast<std::uint32_t>(size));
      put16(central, static_cast<std::uint16_t>(name.size()));
      std::vector<std::uint8_t> extra;
      if (big_size) {
         put16(extra, 0x0001);
         put16(extra, big_offset ? 24 : 16);
         put64(extra, size);
         put64(extra, size);
      }
      if (big_offset) {
         if (big_size) {
            put64(extra, local_offset);
         } else {
            put16(extra, 0x0001);
            put16(extra, 8);
            put64(extra, local_offset);
         }
      }
      put16(central, static_cast<std::uint16_t>(extra.size()));
      put16(central, 0); // comment
      put16(central, 0); // disk
      put16(central, 0); // internal attrs
      put32(central, host ? 0u : (040755u << 16));
      put32(central, big_offset ? 0xffffffffu : static_cast<std::uint32_t>(local_offset));
      central.insert(central.end(), name.begin(), name.end());
      central.insert(central.end(), extra.begin(), extra.end());
      central_entries.push_back(std::move(central));
   };

   for (const auto& dir : collected.empty_dirs) add_entry(dir + "/", nullptr);
   for (const auto& [name, host] : collected.files) add_entry(name, &host);

   const std::uint64_t central_offset = offset;
   std::uint64_t central_size = 0;
   for (const auto& entry : central_entries) {
      write_bytes(entry.data(), entry.size());
      central_size += entry.size();
   }
   const bool zip64 = central_offset >= 0xffffffffull || central_size >= 0xffffffffull ||
      central_entries.size() >= 0xffff;
   if (zip64) {
      std::vector<std::uint8_t> end64;
      put32(end64, 0x06064b50);
      put64(end64, 44);
      put16(end64, 45);
      put16(end64, 45);
      put32(end64, 0);
      put32(end64, 0);
      put64(end64, central_entries.size());
      put64(end64, central_entries.size());
      put64(end64, central_size);
      put64(end64, central_offset);
      const auto end64_at = offset;
      write_bytes(end64.data(), end64.size());
      std::vector<std::uint8_t> locator;
      put32(locator, 0x07064b50);
      put32(locator, 0);
      put64(locator, end64_at);
      put32(locator, 1);
      write_bytes(locator.data(), locator.size());
   }
   std::vector<std::uint8_t> end;
   put32(end, 0x06054b50);
   put16(end, 0);
   put16(end, 0);
   put16(end, zip64 ? 0xffff : static_cast<std::uint16_t>(central_entries.size()));
   put16(end, zip64 ? 0xffff : static_cast<std::uint16_t>(central_entries.size()));
   put32(end, zip64 ? 0xffffffffu : static_cast<std::uint32_t>(central_size));
   put32(end, zip64 ? 0xffffffffu : static_cast<std::uint32_t>(central_offset));
   put16(end, 0);
   write_bytes(end.data(), end.size());
   if (std::fclose(out) != 0) {
      close.f = nullptr;
      throw std::runtime_error("closing " + u8s(partial) + " failed");
   }
   close.f = nullptr;
   std::error_code ec;
   std::filesystem::remove(target, ec);
   std::filesystem::rename(partial, target, ec);
   if (ec) {
      std::filesystem::remove(partial, ec);
      throw std::runtime_error("cannot move ROM set into place");
   }
}

bool is_dir_link(const std::filesystem::path& path)
{
   std::error_code ec;
   const auto status = std::filesystem::symlink_status(path, ec);
   if (!ec && std::filesystem::is_symlink(status)) return true;
   std::filesystem::path target;
   return win::junction_target(path, target);
}

void remove_dir_link(const std::filesystem::path& path)
{
   win::remove_link_path(path);
}

} // namespace

Result import_root(const std::filesystem::path& root_path,
                   const std::filesystem::path& roms_path,
                   bool make_link)
{
   try {
      std::error_code ec;
      const auto root = std::filesystem::canonical(root_path, ec);
      if (ec) throw std::runtime_error("root is not a directory: " + u8s(root_path));
      const auto sets = identify(root);
      if (sets.size() != 1)
         throw std::runtime_error("expected exactly one known game executable under games/<title>/game");
      std::cout << sets[0] << "\n";
      if (roms_path.empty()) return Result::success();
      const auto roms = std::filesystem::absolute(roms_path, ec);
      std::filesystem::create_directories(roms);
      if (make_link) {
         const auto target = roms / sets[0];
         std::error_code lex;
         const bool exists = std::filesystem::exists(std::filesystem::symlink_status(target, lex)) || !lex;
         if (target == root || target.string().rfind(u8s(root) + std::string(1, std::filesystem::path::preferred_separator), 0) == 0 || exists)
            throw std::runtime_error("refusing a recursive link or existing destination: " + u8s(target));
         bool linked = false;
#ifdef _WIN32
         linked = win::create_junction(target, root);
#else
         std::filesystem::create_directory_symlink(root, target, ec);
         linked = !ec;
#endif
         if (!linked) throw std::runtime_error("could not create the directory link " + u8s(target));
         if (!std::filesystem::equivalent(target, root, ec))
            throw std::runtime_error("could not verify the new link");
         std::cout << u8s(target) << "\n";
         return Result::success();
      }
      const auto target = roms / (sets[0] + ".zip");
      const auto old_link = roms / sets[0];
      std::error_code lex;
      const auto old_status = std::filesystem::symlink_status(old_link, lex);
      const bool old_exists = !lex && std::filesystem::exists(old_status);
      const bool old_is_link = old_exists && is_dir_link(old_link);
      if (old_exists && !old_is_link)
         throw std::runtime_error("existing folder " + u8s(old_link) + ": remove it first, or use --link to keep a folder set");
      if (old_exists && old_is_link) {
         const auto a = std::filesystem::weakly_canonical(old_link, ec);
         const auto b = std::filesystem::weakly_canonical(root, ec);
         if (ec || a != b)
            throw std::runtime_error("existing link " + u8s(old_link) + " points elsewhere; remove it first");
      }
      std::error_code exists_ec;
      if (std::filesystem::exists(std::filesystem::symlink_status(target, exists_ec)))
         throw std::runtime_error("existing destination: " + u8s(target));
      auto collected = collect(root);
      if (collected.files.empty()) throw std::runtime_error("the extracted root has no files");
      build_zip(target, collected);
      if (old_exists && old_is_link) {
         remove_dir_link(old_link);
         std::cout << "Replaced the link " << u8s(old_link) << " with " << u8s(target) << "\n";
      }
      const auto bytes = std::filesystem::file_size(target, ec);
      std::cout << u8s(target) << ": " << collected.files.size() << " files, "
                << (ec ? 0.0 : double(bytes) / (1024.0 * 1024.0 * 1024.0)) << " GB\n";
      return Result::success();
   } catch (const std::exception& e) {
      return Result::failure(e.what());
   }
}

} // namespace spike3::extract::image
