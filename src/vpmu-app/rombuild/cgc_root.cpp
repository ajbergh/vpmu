// license:BSD-3-Clause

// The legacy Chicago Gaming Pulp Fiction developer build from an extracted root filesystem:
// scripts/cgc/make_pf_romset.py, ported into rombuild.

#include "internal.h"
#include "builder.h"

#include "spike_extract_hash.hpp"

#include <zlib.h>

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <set>
#include <sstream>

namespace rombuild
{

namespace
{

const std::vector<std::string> kPfFiles = {
   "/home/ubuntu/pin/pin",
   "/home/ubuntu/pin/pru_spi.bin",
   "/lib/ld-linux-armhf.so.3",
   "/etc/ld.so.cache",
   "/lib/arm-linux-gnueabihf/libc.so.6",
   "/lib/arm-linux-gnueabihf/libdl.so.2",
   "/lib/arm-linux-gnueabihf/libgcc_s.so.1",
   "/lib/arm-linux-gnueabihf/libm.so.6",
   "/lib/arm-linux-gnueabihf/libpthread.so.0",
   "/lib/arm-linux-gnueabihf/librt.so.1",
   "/usr/lib/arm-linux-gnueabihf/libFLAC.so.8",
   "/usr/lib/arm-linux-gnueabihf/libSDL_mixer-1.2.so.0",
   "/usr/lib/arm-linux-gnueabihf/libasound.so.2",
   "/usr/lib/arm-linux-gnueabihf/libdrm.so.2",
   "/usr/lib/arm-linux-gnueabihf/libmad.so.0",
   "/usr/lib/arm-linux-gnueabihf/libmikmod.so.2",
   "/usr/lib/arm-linux-gnueabihf/libogg.so.0",
   "/usr/lib/arm-linux-gnueabihf/libvorbis.so.0",
   "/usr/lib/arm-linux-gnueabihf/libvorbisfile.so.3",
   "/usr/local/lib/libSDL-1.2.so.0",
   "/usr/local/lib/libz.so.1",
   "/usr/share/alsa/alsa.conf",
   "/usr/share/alsa/cards/aliases.conf",
   "/usr/share/alsa/pcm/default.conf",
   "/usr/share/alsa/pcm/dmix.conf",
   "/usr/share/alsa/pcm/dsnoop.conf"};
const std::map<std::string, std::vector<std::string>> kPfExtra = {
   {"pulpf_104", {
       "/lib/arm-linux-gnueabihf/libcrypto.so.1.0.0",
       "/opt/scorbit/lib/libscorbit_sdk.so.2",
       "/usr/local/lib/libjansson.so.4"}}};
const std::string kPfBanks = "/home/ubuntu/pin/data";

std::string normalize_guest(std::string path)
{
   std::vector<std::string> parts;
   std::size_t start = 0;
   while (start <= path.size()) {
      const auto end = path.find('/', start);
      const auto part = path.substr(start, end == std::string::npos ? std::string::npos : end - start);
      if (!part.empty() && part != ".") {
         if (part == "..") {
            if (!parts.empty()) parts.pop_back();
         } else parts.push_back(part);
      }
      if (end == std::string::npos) break;
      start = end + 1;
   }
   std::string out = "/";
   for (std::size_t i = 0; i < parts.size(); ++i) {
      if (i) out += "/";
      out += parts[i];
   }
   return out;
}

fs::path host_path(const fs::path& rootfs, const std::string& guest_in, int depth = 0)
{
   if (depth > 16) throw BuildError("symlink loop at " + guest_in);
   const std::string guest = normalize_guest(guest_in);
   std::vector<std::string> parts;
   {
      std::size_t start = 0;
      while (start < guest.size()) {
         while (start < guest.size() && guest[start] == '/') ++start;
         if (start >= guest.size()) break;
         const auto end = guest.find('/', start);
         parts.push_back(guest.substr(start, end == std::string::npos ? std::string::npos : end - start));
         if (end == std::string::npos) break;
         start = end + 1;
      }
   }
   std::string at = "/";
   for (std::size_t i = 0; i < parts.size(); ++i) {
      std::string nxt = at == "/" ? "/" + parts[i] : at + "/" + parts[i];
      fs::path host = rootfs;
      for (const auto& component : [&] {
              std::vector<std::string> v;
              std::size_t start = 0;
              const auto rel = nxt.front() == '/' ? nxt.substr(1) : nxt;
              while (start <= rel.size()) {
                 const auto end = rel.find('/', start);
                 const auto part = rel.substr(start, end == std::string::npos ? std::string::npos : end - start);
                 if (!part.empty()) v.push_back(part);
                 if (end == std::string::npos) break;
                 start = end + 1;
              }
              return v;
           }())
         host /= path_u8(component);
      std::error_code ec;
      const auto status = fs::symlink_status(host, ec);
      if (!ec && fs::is_symlink(status)) {
         std::string target = u8(fs::read_symlink(host, ec));
         if (ec) throw BuildError("Could not read link " + nxt);
         std::replace(target.begin(), target.end(), '\\', '/');
         if (target.rfind("//?/", 0) == 0) target = target.substr(4);
         const std::string lower = [&] {
            std::string s = target;
            std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return char(std::tolower(c)); });
            return s;
         }();
         const auto cut = lower.find("/rootfs/");
         if (cut != std::string::npos) target = "/" + target.substr(cut + 8);
         else if (target.empty() || target.front() != '/')
            target = (at == "/" ? "" : at) + "/" + target;
         std::string rest;
         for (std::size_t j = i + 1; j < parts.size(); ++j)
            rest += (rest.empty() ? "" : "/") + parts[j];
         return host_path(rootfs, normalize_guest(target) + (rest.empty() ? "" : "/" + rest), depth + 1);
      }
      at = std::move(nxt);
   }
   fs::path result = rootfs;
   for (const auto& part : parts) result /= path_u8(part);
   return result;
}

std::pair<std::uint32_t, std::string> file_hashes(const fs::path& path)
{
   std::ifstream in(path, std::ios::binary);
   if (!in) throw BuildError("Cannot read " + u8(path));
   std::uint32_t crc = static_cast<std::uint32_t>(crc32(0, nullptr, 0));
   spike3::extract::hash::Sha1 sha;
   std::vector<char> buffer(1 << 20);
   while (in) {
      in.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
      const auto got = in.gcount();
      if (got > 0) {
         crc = static_cast<std::uint32_t>(crc32(crc, reinterpret_cast<const Bytef*>(buffer.data()),
                                                static_cast<uInt>(got)));
         sha.update(buffer.data(), static_cast<std::size_t>(got));
      }
   }
   return {crc, sha.hex_finish()};
}

} // namespace

std::string Builder::build_pulp_fiction_root(const fs::path& rootfs_in,
                                             const std::string& set_name,
                                             const fs::path& roms_dir,
                                             const CgcRootOptions& options)
{
   std::error_code ec;
   const fs::path rootfs = fs::absolute(rootfs_in, ec);
   if (ec || !fs::is_directory(rootfs, ec))
      throw BuildError("The root filesystem folder is not there: " + u8(rootfs_in));
   std::vector<std::string> guests = kPfFiles;
   const auto extra = kPfExtra.find(set_name);
   if (extra != kPfExtra.end())
      guests.insert(guests.end(), extra->second.begin(), extra->second.end());
   const auto banks_host = host_path(rootfs, kPfBanks);
   if (!fs::is_directory(banks_host, ec))
      throw BuildError("The root filesystem has no sound-bank folder " + kPfBanks);
   std::vector<std::string> banks;
   for (const auto& entry : fs::directory_iterator(banks_host, ec)) {
      const std::string name = u8(entry.path().filename());
      if (name.size() >= 4 && name.compare(name.size() - 4, 4, ".bnk") == 0)
         banks.push_back(name);
   }
   std::sort(banks.begin(), banks.end());
   for (const auto& bank : banks)
      guests.push_back(kPfBanks + "/" + bank);

   const fs::path out = fs::path(roms_dir) / path_u8(set_name);
   std::vector<std::pair<std::string, fs::path>> files;
   struct Rom { std::string name; int64_t size; std::uint32_t crc; std::string sha; };
   std::vector<Rom> roms;
   for (const auto& guest : guests) {
      const auto host = host_path(rootfs, guest);
      if (!fs::is_regular_file(host, ec))
         throw BuildError("missing: " + guest + " (" + u8(host) + ")");
      files.emplace_back("root" + guest, host);
      const auto dest = [&] {
         fs::path p = out / "root";
         std::size_t start = 0;
         while (start < guest.size()) {
            while (start < guest.size() && guest[start] == '/') ++start;
            if (start >= guest.size()) break;
            const auto end = guest.find('/', start);
            p /= path_u8(guest.substr(start, end == std::string::npos ? std::string::npos : end - start));
            if (end == std::string::npos) break;
            start = end + 1;
         }
         return p;
      }();
      fs::create_directories(dest.parent_path(), ec);
      std::error_code lex;
      if (fs::exists(fs::symlink_status(dest, lex))) {
         fs::remove(dest, ec);
         if (ec) throw BuildError("Cannot replace " + u8(dest));
      }
      std::error_code link_error;
      fs::create_hard_link(host, dest, link_error);
      if (link_error) fs::copy_file(host, dest, fs::copy_options::overwrite_existing, ec);
      if (ec) throw BuildError("Cannot write " + u8(dest));
      say(guest + " " + std::to_string(static_cast<int64_t>(fs::file_size(host, ec))));
      if (guest.rfind(kPfBanks + "/", 0) != 0) {
         const auto [crc, sha] = file_hashes(host);
         roms.push_back({"root" + guest, static_cast<int64_t>(fs::file_size(host, ec)), crc, sha});
      }
   }
   if (!options.rom_block.empty()) {
      std::ofstream block(options.rom_block, std::ios::binary | std::ios::trunc);
      if (!block) throw BuildError("Cannot write " + u8(options.rom_block));
      int64_t at = 0;
      std::ostringstream lines;
      for (const auto& rom : roms) {
         char line[256];
         std::snprintf(line, sizeof(line),
                       "    ROM_LOAD(\"%s\", 0x%08x, 0x%08x, CRC(%08x) SHA1(%s))\n",
                       rom.name.c_str(), static_cast<unsigned>(at), static_cast<unsigned>(rom.size),
                       rom.crc, rom.sha.c_str());
         lines << line;
         at = (at + rom.size + 0xfff) & ~int64_t(0xfff);
      }
      block << "ROM_START(" << set_name << ")\n";
      char region[128];
      std::snprintf(region, sizeof(region), "  ROM_REGION(0x%08x, REGION_USER1, 0)\n",
                    static_cast<unsigned>(at));
      block << region << lines.str() << "ROM_END\n";
   }
   if (options.zip) {
      std::sort(files.begin(), files.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
      std::vector<std::shared_ptr<FoundFile>> found;
      m_inputs.clear();
      for (const auto& [name, host] : files) {
         auto f = std::make_shared<FoundFile>();
         f->name = name;
         f->size = static_cast<int64_t>(fs::file_size(host, ec));
         f->source = 0;
         f->input = static_cast<int>(m_inputs.size());
         m_inputs.push_back([host]() {
            return std::make_unique<ForwardReader>(open_file_stream(host));
         });
         found.push_back(std::move(f));
      }
      write_zip(roms_dir, set_name, found, [](OutFile&) { return std::string(); });
   }
   say(u8(out) + ": " + std::to_string(guests.size()) + " files, " +
       std::to_string(roms.size()) + " of them ROMs");
   return u8(out);
}

} // namespace rombuild
