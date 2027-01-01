// license:BSD-3-Clause

// The legacy Spike 2 developer build from an extracted root partition:
// scripts/spike2/make_romset.py, ported into rombuild.

#include "internal.h"
#include "builder.h"

#include "spike_extract_hash.hpp"

#include <zlib.h>

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <set>
#include <sstream>

namespace rombuild
{

namespace
{

const std::vector<std::string> kRootFiles = {
   "/etc/fstab", "/etc/ld.so.cache", "/usr/local/spike/VERSION.txt"};
const std::set<std::string> kProvided = {
   "libEGL.so.1", "libGLESv2.so.2", "libgstreamer-0.10.so.0", "libgstapp-0.10.so.0",
   "libgstvideo-0.10.so.0", "libasound.so.2", "libglib-2.0.so.0", "libgobject-2.0.so.0"};
const std::vector<std::string> kLibDirs = {"/lib", "/usr/lib"};
constexpr int64_t kRegionLimit = 0xC0000000;
constexpr int64_t kAlign = 0x1000;

std::string normalize_guest(std::string path)
{
   std::vector<std::string> parts;
   for (const auto& part : [&] {
           std::vector<std::string> v;
           std::size_t start = 0;
           while (start <= path.size()) {
              const auto end = path.find('/', start);
              v.push_back(path.substr(start, end == std::string::npos ? std::string::npos : end - start));
              if (end == std::string::npos) break;
              start = end + 1;
           }
           return v;
        }()) {
      if (part.empty() || part == ".") continue;
      if (part == "..") {
         if (!parts.empty()) parts.pop_back();
      } else parts.push_back(part);
   }
   std::string out = "/";
   for (std::size_t i = 0; i < parts.size(); ++i) {
      if (i) out += "/";
      out += parts[i];
   }
   return out;
}

fs::path resolve_guest(const fs::path& root, std::string guest)
{
   for (int i = 0; i < 16; ++i) {
      const auto rel = guest.front() == '/' ? guest.substr(1) : guest;
      const auto host = root / path_u8(rel);
      std::error_code ec;
      const auto status = fs::symlink_status(host, ec);
      if (!ec && fs::is_symlink(status)) {
         const auto target = u8(fs::read_symlink(host, ec));
         if (ec) throw BuildError("Could not read link " + guest);
         if (!target.empty() && target.front() == '/') guest = target;
         else {
            const auto slash = guest.find_last_of('/');
            const auto base = slash == std::string::npos ? std::string() : guest.substr(0, slash);
            guest = normalize_guest((base.empty() ? "/" : base) + "/" + target);
         }
         continue;
      }
      return host;
   }
   throw BuildError("Symlink loop at " + guest);
}

struct ElfNeeds
{
   std::string interpreter;
   std::vector<std::string> needed;
};

ElfNeeds elf_needs(const fs::path& path)
{
   std::ifstream in(path, std::ios::binary);
   if (!in) throw BuildError("Cannot read " + u8(path));
   std::vector<uint8_t> e;
   in.seekg(0, std::ios::end);
   const auto size = in.tellg();
   if (size < 0) throw BuildError("Cannot read " + u8(path));
   e.resize(static_cast<std::size_t>(size));
   in.seekg(0, std::ios::beg);
   if (size > 0) in.read(reinterpret_cast<char*>(e.data()), static_cast<std::streamsize>(size));
   if (e.size() < 52 || std::memcmp(e.data(), "\x7f""ELF", 4) != 0 || e[4] != 1)
      return {};
   auto u16 = [&](std::size_t o) -> std::uint16_t {
      return o + 2 <= e.size() ? std::uint16_t(e[o] | (std::uint16_t(e[o + 1]) << 8)) : 0;
   };
   auto u32 = [&](std::size_t o) -> std::uint32_t {
      if (o + 4 > e.size()) return 0;
      return std::uint32_t(e[o]) | (std::uint32_t(e[o + 1]) << 8) |
         (std::uint32_t(e[o + 2]) << 16) | (std::uint32_t(e[o + 3]) << 24);
   };
   const std::uint32_t phoff = u32(28);
   const std::uint16_t phentsize = u16(42);
   const std::uint16_t phnum = u16(44);
   struct Load { std::uint32_t vaddr, offset, filesz; };
   std::vector<Load> loads;
   std::pair<std::uint32_t, std::uint32_t> dynamic;
   bool has_dynamic = false;
   std::string interp;
   for (std::uint16_t i = 0; i < phnum; ++i) {
      const std::size_t p = static_cast<std::size_t>(phoff) + i * phentsize;
      if (p + 20 > e.size()) break;
      const std::uint32_t kind = u32(p), offset = u32(p + 4), vaddr = u32(p + 8), filesz = u32(p + 16);
      if (kind == 1) loads.push_back({vaddr, offset, filesz});
      else if (kind == 2) { dynamic = {offset, filesz}; has_dynamic = true; }
      else if (kind == 3) {
         if (offset + filesz <= e.size()) {
            interp.assign(reinterpret_cast<const char*>(e.data() + offset), filesz);
            interp = interp.substr(0, interp.find('\0'));
         }
      }
   }
   ElfNeeds result;
   result.interpreter = interp;
   if (!has_dynamic) return result;
   std::vector<std::pair<std::uint32_t, std::uint32_t>> entries;
   for (std::uint32_t o = dynamic.first; o + 8 <= dynamic.first + dynamic.second && o + 8 <= e.size(); o += 8)
      entries.emplace_back(u32(o), u32(o + 4));
   std::uint32_t strtab_vaddr = 0;
   bool have_strtab = false;
   for (const auto& [tag, value] : entries)
      if (tag == 5) { strtab_vaddr = value; have_strtab = true; break; }
   if (!have_strtab) return result;
   std::uint32_t strtab = 0;
   bool mapped = false;
   for (const auto& load : loads) {
      if (load.vaddr <= strtab_vaddr && strtab_vaddr < load.vaddr + load.filesz) {
         strtab = load.offset + (strtab_vaddr - load.vaddr);
         mapped = true;
         break;
      }
   }
   if (!mapped) return result;
   for (const auto& [tag, value] : entries) {
      if (tag != 1) continue;
      const std::size_t at = static_cast<std::size_t>(strtab) + value;
      if (at >= e.size()) continue;
      const auto end = std::find(e.begin() + static_cast<std::ptrdiff_t>(at), e.end(), 0);
      result.needed.emplace_back(reinterpret_cast<const char*>(e.data() + at),
                                 static_cast<std::size_t>(end - (e.begin() + static_cast<std::ptrdiff_t>(at))));
   }
   return result;
}

std::vector<std::string> libraries(const fs::path& root, const fs::path& program)
{
   const auto first = elf_needs(program);
   std::vector<std::string> found;
   if (!first.interpreter.empty()) found.push_back(first.interpreter);
   std::vector<std::string> queue = first.needed;
   std::set<std::string> seen;
   while (!queue.empty()) {
      const std::string soname = queue.front();
      queue.erase(queue.begin());
      if (seen.count(soname) || kProvided.count(soname) || soname.rfind("ld-linux", 0) == 0)
         continue;
      seen.insert(soname);
      bool located = false;
      for (const auto& dir : kLibDirs) {
         const std::string guest = dir + "/" + soname;
         std::error_code ec;
         const auto host = resolve_guest(root, guest);
         if (fs::is_regular_file(host, ec)) {
            found.push_back(guest);
            const auto needs = elf_needs(host);
            queue.insert(queue.end(), needs.needed.begin(), needs.needed.end());
            located = true;
            break;
         }
      }
      if (!located) throw BuildError(soname + " is not on the root partition");
   }
   return found;
}

bool is_rom(const std::string& name)
{
   if (name.rfind("root/", 0) == 0) return true;
   return name.find('/') == std::string::npos &&
      !(name.rfind("image", 0) == 0 && name.size() >= 4 &&
        name.compare(name.size() - 4, 4, ".bin") == 0);
}

std::pair<std::uint32_t, std::string> hashes(const fs::path& host)
{
   std::ifstream in(host, std::ios::binary);
   if (!in) throw BuildError("Cannot read " + u8(host));
   std::uint32_t crc = static_cast<std::uint32_t>(crc32(0, nullptr, 0));
   spike3::extract::hash::Sha1 sha;
   std::vector<char> buffer(4 << 20);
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

void collect_game_files(const fs::path& root, const fs::path& game_dir, const std::string& prefix,
                        std::vector<std::pair<std::string, fs::path>>& out)
{
   std::error_code ec;
   std::vector<fs::directory_entry> dirs, files;
   for (fs::directory_iterator it(game_dir, fs::directory_options::skip_permission_denied, ec), end;
        !ec && it != end; it.increment(ec)) {
      std::error_code sec;
      const auto status = it->symlink_status(sec);
      if (sec) continue;
      if (fs::is_directory(status) && !fs::is_symlink(status)) dirs.push_back(*it);
      else if (fs::is_regular_file(it->status(sec)) && !sec) files.push_back(*it);
   }
   std::sort(dirs.begin(), dirs.end(), [](const auto& a, const auto& b) { return u8(a.path().filename()) < u8(b.path().filename()); });
   std::sort(files.begin(), files.end(), [](const auto& a, const auto& b) { return u8(a.path().filename()) < u8(b.path().filename()); });
   for (const auto& f : files) {
      const std::string name = prefix.empty() ? u8(f.path().filename()) : prefix + "/" + u8(f.path().filename());
      out.emplace_back(name, f.path());
   }
   for (const auto& dir : dirs) {
      const std::string child = prefix.empty() ? u8(dir.path().filename()) : prefix + "/" + u8(dir.path().filename());
      collect_game_files(root, dir.path(), child, out);
   }
   (void)root;
}

std::string hex_crc(std::uint32_t value)
{
   char text[16];
   std::snprintf(text, sizeof(text), "%08x", value);
   return text;
}

} // namespace

std::string Builder::build_spike2_root(const fs::path& root_in, const std::string& game_folder,
                                       const std::string& set_name, const fs::path& roms_dir,
                                       const Spike2RootOptions& options)
{
   std::error_code ec;
   const fs::path root = fs::absolute(root_in, ec);
   if (ec || !fs::is_directory(root, ec))
      throw BuildError("The root partition folder is not there: " + u8(root_in));
   const fs::path game_dir = root / "games" / path_u8(game_folder);
   if (!fs::is_directory(game_dir, ec))
      throw BuildError("No game folder " + game_folder + " under " + u8(root / "games"));
   std::vector<std::pair<std::string, fs::path>> files;
   collect_game_files(root, game_dir, "", files);
   const auto program = game_dir / "game";
   if (!fs::is_regular_file(program, ec))
      throw BuildError("No game program at " + u8(program));
   for (const auto& guest : libraries(root, program)) {
      const auto host = resolve_guest(root, guest);
      if (!fs::is_regular_file(host, ec))
         throw BuildError("The root partition has no " + guest);
      files.emplace_back("root" + guest, host);
   }
   for (const auto& guest : kRootFiles) {
      const auto host = resolve_guest(root, guest);
      if (!fs::is_regular_file(host, ec))
         throw BuildError("The root partition has no " + guest);
      files.emplace_back("root" + guest, host);
   }
   if (!options.boot_dir.empty()) {
      const auto host = options.boot_dir / "zImage";
      if (!fs::is_regular_file(host, ec))
         throw BuildError("No zImage in " + u8(options.boot_dir));
      files.emplace_back("boot/zImage", host);
   }
   std::set<std::string> lower_names;
   for (const auto& [name, host] : files) {
      std::string lower = name;
      std::transform(lower.begin(), lower.end(), lower.begin(),
                     [](unsigned char c) { return char(std::tolower(c)); });
      if (!lower_names.insert(lower).second)
         throw BuildError("Two files have the same ROM name: " + name);
   }
   std::vector<std::pair<std::string, fs::path>> roms;
   for (const auto& item : files)
      if (is_rom(item.first)) roms.push_back(item);
   int64_t at = 0;
   for (const auto& [name, host] : roms) {
      (void)name;
      const int64_t size = static_cast<int64_t>(fs::file_size(host, ec));
      at = (at + size + kAlign - 1) / kAlign * kAlign;
   }
   if (at > kRegionLimit)
      throw BuildError("The ROMs do not fit one region");

   std::string target;
   if (!options.no_zip) {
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
      target = write_zip(roms_dir, set_name, found, [](OutFile&) { return std::string(); });
      say(target + ": " + std::to_string(files.size()) + " files, " +
          std::to_string(ec ? 0.0 : double(fs::file_size(path_u8(target), ec)) / (1024.0 * 1024.0 * 1024.0)) +
          " GB");
   }
   if (options.folder) {
      const auto folder_out = fs::path(roms_dir) / path_u8(set_name);
      for (const auto& [name, host] : files) {
         fs::path dest = folder_out;
         for (const auto& component : [&] {
                 std::vector<std::string> parts;
                 std::size_t start = 0;
                 while (start <= name.size()) {
                    const auto end = name.find('/', start);
                    parts.push_back(name.substr(start, end == std::string::npos ? std::string::npos : end - start));
                    if (end == std::string::npos) break;
                    start = end + 1;
                 }
                 return parts;
              }()) dest /= path_u8(component);
         fs::create_directories(dest.parent_path(), ec);
         std::error_code lex;
         if (fs::exists(fs::symlink_status(dest, lex))) continue;
         std::error_code link_error;
         fs::create_hard_link(host, dest, link_error);
         if (link_error) fs::copy_file(host, dest, fs::copy_options::overwrite_existing, ec);
      }
   }

   if (!options.rom_block.empty()) {
      std::ofstream block(options.rom_block, std::ios::binary | std::ios::trunc);
      if (!block) throw BuildError("Cannot write " + u8(options.rom_block));
      block << "ROM_START(" << set_name << ")\n";
      char line[256];
      std::snprintf(line, sizeof(line), "  ROM_REGION(0x%08x, REGION_USER1, 0)\n", static_cast<unsigned>(at));
      block << line;
      int64_t offset = 0;
      for (const auto& [name, host] : roms) {
         const int64_t size = static_cast<int64_t>(fs::file_size(host, ec));
         const auto [crc, sha] = hashes(host);
         std::snprintf(line, sizeof(line),
                       "    ROM_LOAD(\"%s\", 0x%08x, 0x%08x, CRC(%08x) SHA1(%s))\n",
                       name.c_str(), static_cast<unsigned>(offset), static_cast<unsigned>(size),
                       crc, sha.c_str());
         block << line;
         offset = (offset + size + kAlign - 1) / kAlign * kAlign;
      }
      block << "ROM_END\n";
   }
   const int64_t mapped_bytes = [&] {
      int64_t total = 0;
      for (const auto& [name, host] : files)
         if (!is_rom(name)) total += static_cast<int64_t>(fs::file_size(host, ec));
      return total;
   }();
   say("ROMs: " + std::to_string(roms.size()) + " files, " + std::to_string(at / 1048576.0) +
       " MB; mapped on demand: " + std::to_string(files.size() - roms.size()) + " files, " +
       std::to_string(mapped_bytes / (1024.0 * 1024.0 * 1024.0)) + " GB");
   return !target.empty() ? target : (options.folder ? u8(fs::path(roms_dir) / path_u8(set_name)) : std::string());
}

} // namespace rombuild
