#include "spike_extract_image.hpp"

#include "spike_extract_crypto.hpp"
#include "spike_extract_direct.hpp"
#include "spike_extract_filesystem.hpp"
#include "spike_extract_hash.hpp"
#include "spike_extract_win.hpp"

#include "nlohmann/json.hpp"

#include <algorithm>
#include <thread>
#include <chrono>
#include <array>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <map>
#include <set>
#include <sstream>
#include <stdexcept>
#include <system_error>
#include <unordered_set>

#ifdef _WIN32
#include <windows.h>
#endif

namespace spike3::extract::image {

using namespace fs;

namespace {

const std::vector<std::string> kMutableNs = {"data", "connectivity", "tmp", "var/tmp"};
constexpr std::array<std::uint8_t, 16> kHmacKey = {
   0x8e, 0x1f, 0x55, 0x43, 0xc2, 0xf5, 0x4a, 0x11, 0x73, 0x3a, 0x28, 0x2a, 0x2f, 0x87, 0xc0, 0x06};

std::string lower(std::string s)
{
   std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return char(std::tolower(c)); });
   return s;
}

void emit_log(const ExtractRequest& request, const std::string& line)
{
   if (request.log) request.log(line);
   else std::cout << line << "\n";
}

std::string path_slash(const std::filesystem::path& p)
{
   std::string s = u8s_generic(p);
   return s;
}

std::filesystem::path real_path(const std::filesystem::path& p)
{
   std::error_code ec;
   auto c = std::filesystem::weakly_canonical(std::filesystem::absolute(p), ec);
   return ec ? std::filesystem::absolute(p).lexically_normal() : c;
}

std::string norm_case(std::string s)
{
#ifdef _WIN32
   return lower(std::move(s));
#else
   return s;
#endif
}

bool inside_root(const std::filesystem::path& root, const std::filesystem::path& path)
{
   const auto r = norm_case(u8s_generic(real_path(root)));
   const auto p = norm_case(u8s_generic(real_path(path)));
   if (r == p) return true;
   return p.size() > r.size() && p.compare(0, r.size(), r) == 0 && p[r.size()] == '/';
}

std::string relative_to(const std::filesystem::path& root, const std::filesystem::path& path)
{
   std::error_code ec;
   auto rel = std::filesystem::relative(path, root, ec);
   if (ec) return path_slash(path);
   return u8s_generic(rel);
}

void validate_component(const std::string& component, const std::string& relative)
{
   if (component.empty() || component == "." || component == "..")
      throw std::runtime_error("unsafe guest path component in " + relative);
   if (component.find('\0') != std::string::npos)
      throw std::runtime_error("guest path contains NUL");
#ifdef _WIN32
   static const std::string forbidden = "<>:\"\\|?*";
   static const std::set<std::string> reserved = {
      "CON", "PRN", "AUX", "NUL", "CLOCK$", "COM1", "COM2", "COM3", "COM4", "COM5",
      "COM6", "COM7", "COM8", "COM9", "LPT1", "LPT2", "LPT3", "LPT4", "LPT5", "LPT6",
      "LPT7", "LPT8", "LPT9"};
   if (component.back() == ' ' || component.back() == '.')
      throw std::runtime_error("guest path cannot be represented safely on Windows: " + relative);
   for (unsigned char c : component)
      if (c < 32 || forbidden.find(char(c)) != std::string::npos)
         throw std::runtime_error("guest path cannot be represented safely on Windows: " + relative);
   const auto dot = component.find('.');
   std::string stem = component.substr(0, dot);
   std::transform(stem.begin(), stem.end(), stem.begin(), [](unsigned char c) { return char(std::toupper(c)); });
   if (reserved.count(stem))
      throw std::runtime_error("guest path cannot be represented safely on Windows: " + relative);
#else
   (void)component;
   (void)relative;
#endif
}

std::filesystem::path join_guest_path(const std::filesystem::path& dest,
                                      const std::string& relative,
                                      bool follow_leaf = true)
{
   if (relative.empty()) return dest;
   std::vector<std::string> parts;
   std::size_t start = 0;
   while (start <= relative.size()) {
      const auto end = relative.find('/', start);
      const auto part = relative.substr(start, end == std::string::npos ? std::string::npos : end - start);
      validate_component(part, relative);
      parts.push_back(part);
      if (end == std::string::npos) break;
      start = end + 1;
   }
   auto target = dest;
   for (const auto& p : parts) target /= std::filesystem::u8path(p);
   const auto root_resolved = real_path(dest);
   const auto target_resolved = follow_leaf
      ? real_path(target)
      : (real_path(target.parent_path()) / target.filename());
   if (!inside_root(root_resolved, target_resolved))
      throw std::runtime_error("guest path escapes extraction root: " + relative);
   return target;
}

std::filesystem::path join_guest_path_under(const std::filesystem::path& root,
                                             const std::string& relative)
{
   if (relative.empty()) return root;
   std::filesystem::path target = root;
   std::size_t start = 0;
   while (start <= relative.size()) {
      const auto end = relative.find('/', start);
      const auto part = relative.substr(start, end == std::string::npos ? std::string::npos : end - start);
      validate_component(part, relative);
      target /= std::filesystem::u8path(part);
      if (end == std::string::npos) break;
      start = end + 1;
   }
   return target;
}

std::vector<std::uint8_t> read_file(const std::filesystem::path& path, std::size_t max = 0)
{
#ifdef _WIN32
   std::ifstream f(path, std::ios::binary);
#else
   std::ifstream f(path, std::ios::binary);
#endif
   if (!f) throw std::runtime_error("cannot read " + u8s(path));
   if (max) {
      std::vector<std::uint8_t> out(max + 1);
      f.read(reinterpret_cast<char*>(out.data()), static_cast<std::streamsize>(max + 1));
      out.resize(static_cast<std::size_t>(f.gcount()));
      return out;
   }
   f.seekg(0, std::ios::end);
   const auto size = f.tellg();
   f.seekg(0, std::ios::beg);
   std::vector<std::uint8_t> out(static_cast<std::size_t>(size));
   if (size > 0) f.read(reinterpret_cast<char*>(out.data()), static_cast<std::streamsize>(size));
   return out;
}

bool write_all(const std::filesystem::path& path, const std::uint8_t* data, std::size_t size)
{
   if (!path.parent_path().empty()) std::filesystem::create_directories(path.parent_path());
#ifdef _WIN32
   std::FILE* f = _wfopen(path.c_str(), L"wb");
#else
   std::FILE* f = std::fopen(path.c_str(), "wb");
#endif
   if (!f) return false;
   const std::size_t wrote = size ? std::fwrite(data, 1, size, f) : 0;
   std::fclose(f);
   return wrote == size;
}

bool write_text(const std::filesystem::path& path, const std::string& text)
{
   if (!path.parent_path().empty()) std::filesystem::create_directories(path.parent_path());
   std::ofstream f(path, std::ios::binary | std::ios::trunc);
   if (!f) return false;
   f.write(text.data(), static_cast<std::streamsize>(text.size()));
   return bool(f);
}

bool copy_file_tree(const std::filesystem::path& src, const std::filesystem::path& dst)
{
   std::error_code ec;
   if (!std::filesystem::is_directory(src, ec)) return false;
   std::filesystem::create_directories(dst, ec);
   for (auto it = std::filesystem::recursive_directory_iterator(
           src, std::filesystem::directory_options::skip_permission_denied, ec);
        !ec && it != std::filesystem::recursive_directory_iterator(); ++it) {
      const auto rel = std::filesystem::relative(it->path(), src, ec);
      if (ec) continue;
      const auto target = dst / rel;
      if (std::filesystem::is_symlink(it->symlink_status())) {
         std::error_code se;
         const auto link = std::filesystem::read_symlink(it->path(), se);
         if (!se) {
            std::filesystem::create_directories(target.parent_path(), se);
            std::filesystem::create_symlink(link, target, se);
         }
      } else if (it->is_directory()) {
         std::filesystem::create_directories(target, ec);
      } else {
         std::filesystem::create_directories(target.parent_path(), ec);
         std::filesystem::copy_file(it->path(), target, std::filesystem::copy_options::overwrite_existing, ec);
      }
   }
   return true;
}

void make_writable(const std::filesystem::path& path)
{
   std::error_code ec;
   for (auto it = std::filesystem::recursive_directory_iterator(
           path, std::filesystem::directory_options::skip_permission_denied, ec);
        !ec && it != std::filesystem::recursive_directory_iterator(); ++it) {
      if (std::filesystem::is_symlink(it->symlink_status())) continue;
      auto perms = it->status().permissions();
      perms |= std::filesystem::perms::owner_write;
#ifdef _WIN32
      perms |= std::filesystem::perms::owner_read | std::filesystem::perms::owner_exec;
#endif
      std::filesystem::permissions(it->path(), perms, std::filesystem::perm_options::add, ec);
   }
   std::filesystem::permissions(path, std::filesystem::perms::owner_all, std::filesystem::perm_options::add, ec);
}

// ---------------------------------------------------------------- links

struct PendingDirLink {
   std::filesystem::path stub;
   std::filesystem::path target;
   std::string link;
};

struct LinkResolution {
   std::uint32_t ino = 0;
   std::uint16_t mode = 0;
   std::string path;
};

std::string normalize_guest_path(std::string path)
{
   bool absolute = !path.empty() && path[0] == '/';
   std::vector<std::string> parts;
   for (const auto& p : [&] {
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
      if (p.empty() || p == ".") continue;
      if (p == "..") {
         if (!parts.empty()) parts.pop_back();
      } else parts.push_back(p);
   }
   std::string out = absolute ? "/" : "";
   for (std::size_t i = 0; i < parts.size(); ++i) {
      if (i) out += '/';
      out += parts[i];
   }
   return out.empty() ? "/" : out;
}

std::string guest_dirname(const std::string& path)
{
   const auto slash = path.find_last_of('/');
   if (slash == std::string::npos) return "";
   return path.substr(0, slash);
}

std::string guest_join(const std::string& base, const std::string& rel)
{
   if (!rel.empty() && rel[0] == '/') return normalize_guest_path(rel);
   if (base.empty()) return normalize_guest_path(rel);
   return normalize_guest_path(base + "/" + rel);
}

bool resolve_guest_link(fs::Ext& ext, const std::string& link, const std::string& src,
                        LinkResolution& out, int budget = 16)
{
   std::string path = link.empty() ? "" : (link[0] == '/' ? link : guest_join(guest_dirname(src), link));
   for (int i = 0; i < budget; ++i) {
      path = normalize_guest_path("/" + path);
      try {
         const auto ino = ext.resolve(path);
         const auto [mode, size] = ext.stat(ino);
         (void)size;
         if ((mode & 0xf000) != 0xa000) {
            out = {ino, mode, path};
            return true;
         }
         const auto next = ext.readlink(ino);
         path = guest_join(guest_dirname(path), next);
      } catch (...) {
         return false;
      }
   }
   return false;
}

std::string host_guest_path(const std::filesystem::path& dest, const std::string& root,
                            const std::string& guest)
{
   const std::string base = normalize_guest_path(root.empty() ? "/" : root);
   const std::string norm = normalize_guest_path(guest);
   std::string rel;
   if (base == "/") {
      rel = norm == "/" ? "" : norm.substr(1);
   } else {
      if (norm == base) rel = "";
      else if (norm.size() > base.size() && norm.compare(0, base.size(), base) == 0 && norm[base.size()] == '/')
         rel = norm.substr(base.size() + 1);
      else return {};
   }
   try {
      return join_guest_path(dest, rel).string();
   } catch (...) {
      return {};
   }
}

std::vector<PendingDirLink>& pending_links()
{
   thread_local std::vector<PendingDirLink> pending;
   return pending;
}

void create_symlink_or_materialize(fs::Ext& ext, const std::string& link,
                                   const std::filesystem::path& target,
                                   const std::string& src,
                                   const std::filesystem::path& dest,
                                   const std::string& root)
{
#ifndef _WIN32
   std::error_code ec;
   if (target.parent_path().empty() || std::filesystem::create_directories(target.parent_path(), ec) || !ec) {
      std::filesystem::create_symlink(link, target, ec);
      if (!ec) return;
   }
#endif
   LinkResolution resolved;
   const bool ok = resolve_guest_link(ext, link, src, resolved);
   if (ok && (resolved.mode & 0xf000) == 0x4000) {
      const auto host = host_guest_path(dest, root, resolved.path);
      if (!host.empty()) {
         pending_links().push_back({target, std::filesystem::path(host), link});
         if (!write_text(target, link)) throw std::runtime_error("cannot write link stub " + u8s(target));
         return;
      }
   } else if (ok) {
      if (!target.parent_path().empty()) std::filesystem::create_directories(target.parent_path());
      ext.read_to(resolved.ino, target);
      return;
   }
   if (!target.parent_path().empty()) std::filesystem::create_directories(target.parent_path());
   if (!write_text(target, link)) throw std::runtime_error("cannot write link stub " + u8s(target));
}

void finalize_pending_links()
{
   auto& pending = pending_links();
   while (!pending.empty()) {
      bool progress = false;
      std::vector<PendingDirLink> next;
      for (const auto& item : pending) {
         std::error_code ec;
         if (std::filesystem::is_directory(item.target, ec) && !ec) {
#ifdef _WIN32
            win::remove_link_path(item.stub);
            if (win::create_junction(item.stub, item.target)) {
               progress = true;
               continue;
            }
#endif
            if (!std::filesystem::exists(item.stub, ec)) write_text(item.stub, item.link);
            next.push_back(item);
         } else {
            next.push_back(item);
         }
      }
      if (!progress) {
         pending = std::move(next);
         break;
      }
      pending = std::move(next);
   }
   pending.clear();
}

// ---------------------------------------------------------------- dump

struct DumpStats {
   std::uint64_t files = 0;
   std::uint64_t bytes = 0;
};

void walk_ext(fs::Ext& ext, std::uint32_t ino, const std::string& prefix,
              const std::function<void(const std::string&, std::uint32_t, char)>& visit)
{
   for (const auto& e : ext.readdir(ino)) {
      const auto path = prefix + "/" + e.name;
      if (e.type == 2) {
         visit(path, e.inode, 'd');
         walk_ext(ext, e.inode, path, visit);
      } else {
         visit(path, e.inode, e.type == 7 ? 'l' : 'f');
      }
   }
}

struct DumpEntry
{
   std::string path;
   std::uint32_t inode = 0;
   char kind = 'f';
   std::uint64_t size = 0;
};

DumpStats dump_ext(fs::Ext& ext, std::uint32_t ino, const std::filesystem::path& dest,
                   const std::set<std::string>& skip = {}, const std::string& root = "",
                   const std::function<void(std::uint64_t, std::uint64_t, std::uint64_t, std::uint64_t)>& progress = {})
{
   DumpStats stats;
   std::vector<DumpEntry> entries;
   std::uint64_t total_bytes = 0, total_files = 0;
   walk_ext(ext, ino, "", [&](const std::string& path, std::uint32_t child, char kind) {
      std::string rel = path;
      if (!rel.empty() && rel[0] == '/') rel.erase(0, 1);
      const auto slash = rel.find('/');
      if (!skip.empty() && slash != std::string::npos && skip.count(rel.substr(0, slash))) return;
      if (!skip.empty() && slash == std::string::npos && skip.count(rel)) return;
      DumpEntry entry;
      entry.path = path;
      entry.inode = child;
      entry.kind = kind;
      if (kind == 'f') {
         const auto [mode, size] = ext.stat(child);
         (void)mode;
         entry.size = size;
         total_bytes += size;
         ++total_files;
      }
      entries.push_back(std::move(entry));
   });
   const auto dest_root = real_path(dest);
   std::uint64_t done_bytes = 0, done_files = 0;
   auto last_progress = std::chrono::steady_clock::now();
   for (const auto& entry : entries) {
      std::string rel = entry.path;
      if (!rel.empty() && rel[0] == '/') rel.erase(0, 1);
      const auto target = join_guest_path_under(dest_root, rel);
      if (entry.kind == 'd') {
         std::filesystem::create_directories(target);
      } else if (entry.kind == 'l') {
         std::error_code ec;
         if (!std::filesystem::exists(std::filesystem::symlink_status(target, ec)))
            create_symlink_or_materialize(ext, ext.readlink(entry.inode), target, root + entry.path, dest, root);
      } else {
         std::filesystem::create_directories(target.parent_path());
         ext.read_to(entry.inode, target);
         stats.files++;
         stats.bytes += entry.size;
         done_bytes += entry.size;
         ++done_files;
         if (progress) {
            const auto now = std::chrono::steady_clock::now();
            if (done_files == total_files ||
                now - last_progress >= std::chrono::milliseconds(100)) {
               last_progress = now;
               progress(done_bytes, total_bytes, done_files, total_files);
            }
         }
      }
   }
   finalize_pending_links();
   if (progress) progress(total_bytes, total_bytes, total_files, total_files);
   return stats;
}

DumpStats dump_fat(fs::Fat& fat, const std::filesystem::path& dest,
                   const std::map<std::string, std::string>& canonical = {})
{
   std::filesystem::create_directories(dest);
   std::error_code ec;
   for (const auto& e : fat.readdir()) {
      if (e.directory) continue;
      std::string name = lower(e.name);
      const auto it = canonical.find(name);
      if (it != canonical.end()) name = it->second;
      else name = e.name;
      if (name.find('/') != std::string::npos || name.find('\\') != std::string::npos)
         throw std::runtime_error("unsafe FAT filename: " + name);
      const auto target = join_guest_path(dest, name, false);
      const auto partial = dest / (".spk-extract-" + std::to_string(reinterpret_cast<std::uintptr_t>(&e)));
#ifdef _WIN32
      std::FILE* f = _wfopen(partial.c_str(), L"wb");
#else
      std::FILE* f = std::fopen(partial.c_str(), "wb");
#endif
      if (!f) throw std::runtime_error("cannot write FAT output");
      try {
         fat.read_to(e.first_cluster, e.size, f);
      } catch (...) {
         std::fclose(f);
         std::filesystem::remove(partial, ec);
         throw;
      }
      if (std::fclose(f) != 0) {
         std::filesystem::remove(partial, ec);
         throw std::runtime_error("closing " + u8s(partial) + " failed");
      }
      std::filesystem::rename(partial, target, ec);
      if (ec) {
         std::filesystem::remove(target, ec);
         std::filesystem::rename(partial, target, ec);
      }
   }
   DumpStats stats;
   for (const auto& e : fat.readdir())
      if (!e.directory) { stats.files++; stats.bytes += e.size; }
   return stats;
}

void materialize_state(const std::filesystem::path& dest)
{
   for (const auto& rel : kMutableNs) {
      const auto path = join_guest_path(dest, rel, false);
      std::filesystem::path jtarget;
      if (win::junction_target(path, jtarget)) {
         win::remove_link_path(path);
         std::filesystem::create_directories(path);
      } else {
         std::error_code ec;
         const auto st = std::filesystem::symlink_status(path, ec);
         if (!ec && std::filesystem::is_symlink(st)) {
            const auto link = std::filesystem::read_symlink(path, ec);
            std::filesystem::path seed;
            if (!ec && link.is_relative()) {
               const auto candidate = real_path(path.parent_path() / link);
               if (inside_root(real_path(dest), candidate)) seed = candidate;
            }
            std::filesystem::remove(path, ec);
            std::filesystem::create_directories(path);
            if (!seed.empty() && std::filesystem::is_directory(seed, ec))
               copy_file_tree(seed, path);
         } else {
            std::filesystem::create_directories(path);
         }
      }
      make_writable(path);
   }
}

// ---------------------------------------------------------------- ELF/inspection

struct ElfIdentity {
   std::string platform;
   std::string guest_abi;
   std::string interpreter;
   std::string sha256;
   std::uint64_t size = 0;
   std::string md5;
   std::string hmac_sha1;
};

ElfIdentity inspect_elf(const std::filesystem::path& path)
{
   const auto data = read_file(path);
   if (data.size() < 52 || std::memcmp(data.data(), "\x7f""ELF", 4) != 0)
      throw std::runtime_error("game executable is not an ELF file");
   const std::uint8_t cls = data[4], order = data[5];
   if ((cls != 1 && cls != 2) || order != 1)
      throw std::runtime_error("game executable has an unsupported ELF format");
   auto u16 = [&](std::size_t off) { return std::uint16_t(data[off] | (std::uint16_t(data[off + 1]) << 8)); };
   auto u32 = [&](std::size_t off) {
      return std::uint32_t(data[off]) | (std::uint32_t(data[off + 1]) << 8) |
         (std::uint32_t(data[off + 2]) << 16) | (std::uint32_t(data[off + 3]) << 24);
   };
   auto u64 = [&](std::size_t off) {
      std::uint64_t v = 0;
      for (int i = 7; i >= 0; --i) v = (v << 8) | data[off + i];
      return v;
   };
   const std::uint16_t machine = u16(18);
   std::uint64_t phoff = 0;
   std::uint16_t phentsize = 0, phnum = 0;
   if (cls == 1) {
      phoff = u32(28); phentsize = u16(42); phnum = u16(44);
   } else {
      if (data.size() < 64) throw std::runtime_error("game executable has a truncated ELF64 header");
      phoff = u64(32); phentsize = u16(54); phnum = u16(56);
   }
   const std::uint16_t min_entry = cls == 1 ? 32 : 56;
   if (phnum > 4096 || (phnum && (phentsize < min_entry || phentsize > 4096)))
      throw std::runtime_error("game executable has invalid program headers");
   if (phnum && (phoff > data.size() || static_cast<std::uint64_t>(phnum) * phentsize > data.size() - phoff))
      throw std::runtime_error("game executable has truncated program headers");
   std::string interpreter;
   for (std::uint16_t i = 0; i < phnum; ++i) {
      const std::size_t off = static_cast<std::size_t>(phoff + static_cast<std::uint64_t>(i) * phentsize);
      if (u32(off) != 3) continue;
      std::uint64_t offset = 0, size = 0;
      if (cls == 1) {
         offset = u32(off + 4);
         size = u32(off + 16);
      } else {
         if (phentsize < 40) throw std::runtime_error("game executable has an invalid ELF64 interpreter header");
         offset = u64(off + 8);
         size = u64(off + 32);
      }
      if (!size || size > 4096 || offset + size > data.size())
         throw std::runtime_error("game executable has an invalid interpreter path");
      interpreter.assign(reinterpret_cast<const char*>(data.data() + offset),
                         static_cast<std::size_t>(size));
      interpreter = interpreter.substr(0, interpreter.find('\0'));
      break;
   }
   ElfIdentity id;
   id.interpreter = interpreter;
   if (cls == 1 && machine == 40) {
      if (interpreter.empty()) throw std::runtime_error("Spike 1 static ARM games are not supported");
      id.platform = "spike2";
      id.guest_abi = "armhf";
   } else if (cls == 2 && machine == 183) {
      id.platform = "spike3";
      id.guest_abi = "aarch64";
   } else {
      throw std::runtime_error("game executable is not a supported ARM or AArch64 title");
   }
   hash::Sha256 sha;
   hash::Md5 md5;
   hash::Sha1 sha1;
   sha.update(data.data(), data.size());
   md5.update(data.data(), data.size());
   // hmac-sha1 with fixed key
   hash::Sha1 inner;
   std::array<std::uint8_t, 64> ipad{}, opad{};
   for (int i = 0; i < 64; ++i) {
      const std::uint8_t k = i < 16 ? kHmacKey[i] : 0;
      ipad[i] = std::uint8_t(k ^ 0x36);
      opad[i] = std::uint8_t(k ^ 0x5c);
   }
   inner.update(ipad.data(), ipad.size());
   inner.update(data.data(), data.size());
   const auto inner_d = inner.finish();
   hash::Sha1 outer;
   outer.update(opad.data(), opad.size());
   outer.update(inner_d.data(), inner_d.size());
   (void)sha1;
   id.sha256 = sha.hex_finish();
   id.md5 = md5.hex_finish();
   id.hmac_sha1 = hash::hex(std::span<const std::uint8_t>(outer.finish()));
   id.size = data.size();
   return id;
}

bool guest_loader_matches(const std::filesystem::path& path, const std::string& guest_abi)
{
   int cls = 0, machine = 0;
   if (guest_abi == "armhf") { cls = 1; machine = 40; }
   else if (guest_abi == "aarch64") { cls = 2; machine = 183; }
   else return false;
   try {
      const auto h = read_file(path, 64);
      if (h.size() < 20 || std::memcmp(h.data(), "\x7f""ELF", 4) != 0 || h[5] != 1) return false;
      return h[4] == cls && (h[18] | (h[19] << 8)) == machine;
   } catch (...) {
      return false;
   }
}

struct RootAnalysis {
   nlohmann::json report;
   bool complete = false;
};

nlohmann::json issue_json(const std::string& code, const std::string& message,
                          const std::string& path = "", const std::string& severity = "error")
{
   nlohmann::json j = {{"code", code}, {"severity", severity}, {"message", message}};
   if (!path.empty()) j["path"] = path;
   return j;
}

bool versions_match(const std::string& filename, const std::string& package)
{
   try {
      auto parse = [](const std::string& s) {
         std::vector<int> v;
         std::size_t start = 0;
         while (start <= s.size()) {
            const auto end = s.find('.', start);
            v.push_back(std::stoi(s.substr(start, end == std::string::npos ? std::string::npos : end - start)));
            if (end == std::string::npos) break;
            start = end + 1;
         }
         return v;
      };
      auto f = parse(filename);
      auto p = parse(package);
      if (f.empty() || f.size() > 3 || p.size() != 3) return false;
      while (f.size() < 3) f.push_back(0);
      return f == p;
   } catch (...) {
      return false;
   }
}

std::pair<std::vector<std::pair<std::string, std::filesystem::path>>, std::vector<std::string>>
game_candidates(const std::filesystem::path& root)
{
   std::vector<std::pair<std::string, std::filesystem::path>> games;
   std::vector<std::string> escapes;
   const auto games_dir = root / "games";
   std::error_code ec;
   if (!std::filesystem::is_directory(games_dir, ec) || !inside_root(root, games_dir))
      return {games, escapes};
   const auto flat = games_dir / "game";
   if (std::filesystem::is_regular_file(flat, ec)) {
      if (inside_root(root, flat)) games.emplace_back("", flat);
      else escapes.push_back(relative_to(root, flat));
   }
   std::vector<std::string> names;
   for (const auto& e : std::filesystem::directory_iterator(games_dir, ec)) {
      const auto name = u8s(e.path().filename());
      if (name == "data" || name == "lost+found" || name == "spk") continue;
      names.push_back(name);
   }
   std::sort(names.begin(), names.end());
   for (const auto& name : names) {
      const auto candidate = games_dir / std::filesystem::u8path(name);
      const auto game = candidate / "game";
      if ((std::filesystem::is_directory(candidate, ec) || std::filesystem::is_regular_file(game, ec)) &&
          (!inside_root(root, candidate) || !inside_root(root, game))) {
         escapes.push_back(relative_to(root, game));
         continue;
      }
      if (std::filesystem::is_directory(candidate, ec) && std::filesystem::is_regular_file(game, ec))
         games.emplace_back(name, game);
   }
   if (games.size() == 2) {
      int flat_idx = games[0].first.empty() ? 0 : (games[1].first.empty() ? 1 : -1);
      if (flat_idx >= 0) {
         const int named_idx = flat_idx == 0 ? 1 : 0;
         // Use the named path when both point to the same loader or are
         // byte-identical (Windows materializes links as copies).
         std::error_code ec2;
         if (std::filesystem::equivalent(games[flat_idx].second, games[named_idx].second, ec2) ||
             std::filesystem::file_size(games[flat_idx].second, ec2) ==
                std::filesystem::file_size(games[named_idx].second, ec2)) {
            return {{games[named_idx]}, escapes};
         }
      }
   }
   return {games, escapes};
}

RootAnalysis analyze_root(const std::filesystem::path& path)
{
   const auto root = real_path(path);
   RootAnalysis out;
   auto& report = out.report;
   report = {{"schema", "kiki-root-inspection/v2"},
             {"path", u8s(root)},
             {"kind", "merged"},
             {"layout_status", "incomplete"},
             {"identity", nlohmann::json::object()},
             {"runtime", nlohmann::json::object()},
             {"issues", nlohmann::json::array()}};
   auto& issues = report["issues"];
   auto add_issue = [&](const std::string& code, const std::string& msg, const std::string& p = "") {
      issues.push_back(issue_json(code, msg, p));
   };
   std::error_code ec;
   if (!std::filesystem::is_directory(root, ec)) {
      report["kind"] = "unrecognized";
      report["layout_status"] = "unrecognized";
      add_issue("not_a_directory", "The selected path is not a directory.");
      out.complete = false;
      return out;
   }
   for (const auto& rel : {"games", "data", "etc/init.d", "games/spk/index"}) {
      const auto p = root / std::filesystem::u8path(rel);
      if (std::filesystem::is_directory(p, ec) && !inside_root(root, p))
         add_issue("path_escapes_root", std::string("The extracted root path ") + rel + " resolves outside the selected root.", rel);
      else if (!std::filesystem::is_directory(p, ec))
         add_issue("missing_required_path", std::string("The extracted root is missing ") + rel + ".", rel);
   }

   const auto index = root / "games" / "spk" / "index";
   std::vector<std::string> indexes;
   if (std::filesystem::is_directory(index, ec) && inside_root(root, index)) {
      for (const auto& e : std::filesystem::directory_iterator(index, ec)) {
         const auto name = u8s(e.path().filename());
         if (name.size() < 5 || name.compare(name.size() - 5, 5, ".sidx") != 0) continue;
         if (!e.is_regular_file(ec)) continue;
         if (!inside_root(root, e.path())) {
            add_issue("path_escapes_root", "The game identity file resolves outside the selected root.", relative_to(root, e.path()));
            continue;
         }
         indexes.push_back(name);
      }
      std::sort(indexes.begin(), indexes.end());
   }
   if (indexes.empty()) {
      add_issue("missing_sidx", "No concrete .sidx file was found under games/spk/index.", "games/spk/index");
   } else {
      std::vector<std::string> versioned;
      for (const auto& n : indexes) {
         const auto stem = n.substr(0, n.size() - 5);
         if (stem.find('-') != std::string::npos) versioned.push_back(n);
      }
      if (versioned.empty()) {
         add_issue("invalid_sidx_identity", "No .sidx filename contains both a game id and version.", "games/spk/index");
      } else if (versioned.size() > 1) {
         add_issue("multiple_sidx", "More than one versioned .sidx identity was found.", "games/spk/index");
      } else {
         const std::string sidx_name = versioned[0];
         const std::string stem = sidx_name.substr(0, sidx_name.size() - 5);
         const auto dash = stem.rfind('-');
         const std::string game_id = stem.substr(0, dash);
         const std::string version_slug = stem.substr(dash + 1);
         std::vector<std::string> aliases;
         for (const auto& n : indexes) if (n != sidx_name) aliases.push_back(n);
         const std::string expected_alias = game_id + ".sidx";
         if (game_id.empty() || version_slug.empty())
            add_issue("invalid_sidx_identity", "The .sidx filename does not contain a game id and version.",
                      "games/spk/index/" + sidx_name);
         else if (!aliases.empty() && !(aliases.size() == 1 && aliases[0] == expected_alias))
            add_issue("multiple_sidx", "The index directory contains more than one game identity.", "games/spk/index");
         else {
            bool aliases_match = true;
            if (!aliases.empty()) {
               try {
                  const auto a = read_file(index / std::filesystem::u8path(sidx_name));
                  const auto b = read_file(index / std::filesystem::u8path(expected_alias));
                  aliases_match = a == b;
               } catch (...) { aliases_match = false; }
               if (!aliases_match)
                  add_issue("multiple_sidx", "The versioned .sidx and its unversioned alias differ.", "games/spk/index");
            }
            if (aliases_match) {
               try {
                  SidxHeader hdr;
                  std::vector<SidxRecord> recs;
                  std::string err;
                  const auto bytes = read_file(index / std::filesystem::u8path(sidx_name));
                  if (!parse_sidx(bytes, hdr, recs, err)) throw std::runtime_error(err);
                  if (hdr.pkg_type != "GAME") throw std::runtime_error("the selected index is not a game package");
                  std::string version_dots = version_slug;
                  std::replace(version_dots.begin(), version_dots.end(), '_', '.');
                  if (!versions_match(version_dots, hdr.version))
                     throw std::runtime_error("the index filename and package header versions disagree");
                  if (hdr.count != recs.size())
                     throw std::runtime_error("the index header count does not match its file records");
                  report["identity"] = {{"game_id", game_id},
                                        {"version", hdr.version},
                                        {"version_slug", version_slug},
                                        {"sidx", "games/spk/index/" + sidx_name}};
               } catch (const std::exception& e) {
                  add_issue("invalid_sidx", e.what(), "games/spk/index/" + sidx_name);
               }
            }
         }
      }
   }

   auto [games, escaped] = game_candidates(root);
   for (const auto& e : escaped)
      add_issue("path_escapes_root", "The game executable resolves outside the selected root.", e);
   if (games.empty()) {
      add_issue("missing_game", "No games/game or games/<title>/game executable was found.", "games");
   } else if (games.size() > 1) {
      add_issue("multiple_games", "More than one supported game executable was found under games.", "games");
   } else {
      const auto& [title_dir, game] = games[0];
      const auto package_title = report["identity"].contains("game_id") ? "" : "";
      (void)package_title;
      if (!title_dir.empty()) report["identity"]["title_dir"] = title_dir;
      report["runtime"]["game_binary"] = relative_to(root, game);
      try {
         const auto elf = inspect_elf(game);
         report["runtime"]["platform"] = elf.platform;
         report["runtime"]["guest_abi"] = elf.guest_abi;
         if (!elf.interpreter.empty()) report["runtime"]["interpreter"] = elf.interpreter;
         report["runtime"]["game_sha256"] = elf.sha256;
      } catch (const std::exception& e) {
         add_issue("unsupported_game_binary", e.what(), relative_to(root, game));
      }
   }

   const std::string platform = report["runtime"].value("platform", std::string());
   if (platform == "spike2" || platform == "spike3") {
      const auto connectivity = root / "connectivity";
      if (std::filesystem::is_directory(connectivity, ec) && !inside_root(root, connectivity))
         add_issue("path_escapes_root", "The extracted root path connectivity resolves outside the selected root.", "connectivity");
      else if (!std::filesystem::is_directory(connectivity, ec))
         add_issue("missing_required_path", "The extracted root is missing connectivity.", "connectivity");
      for (const auto& rel : kMutableNs) {
         const auto p = root / std::filesystem::u8path(rel);
         const auto st = std::filesystem::symlink_status(p, ec);
         if (!ec && std::filesystem::is_symlink(st))
            add_issue("mutable_namespace_symlink", "The mutable namespace " + rel + " must be a real directory, not a symbolic link.", rel);
         else if (!ec && std::filesystem::exists(st) && !std::filesystem::is_directory(st))
            add_issue("invalid_mutable_namespace", "The mutable namespace " + rel + " is not a directory.", rel);
      }
   }
   const std::string interpreter = report["runtime"].value("interpreter", std::string());
   if (platform == "spike3" && interpreter.empty())
      add_issue("missing_interpreter", "The Spike 3 game executable does not declare its guest loader.",
                report["runtime"].value("game_binary", std::string()));
   if (!interpreter.empty()) {
      std::string normalized = interpreter;
      std::replace(normalized.begin(), normalized.end(), '\\', '/');
      while (!normalized.empty() && normalized.front() == '/') normalized.erase(0, 1);
      if (normalized == ".." || normalized.rfind("../", 0) == 0)
         add_issue("invalid_interpreter", "The game executable declares a loader outside the extracted root.");
      else {
         const auto loader = root / std::filesystem::u8path(normalized);
         report["runtime"]["loader"] = normalized;
         if (std::filesystem::is_regular_file(loader, ec) && !inside_root(root, loader))
            add_issue("path_escapes_root", "The guest loader resolves outside the selected root.", normalized);
         else if (!std::filesystem::is_regular_file(loader, ec))
            add_issue("missing_interpreter", "The extracted root is missing the game executable's guest loader.", normalized);
         else if (!guest_loader_matches(loader, report["runtime"].value("guest_abi", std::string())))
            add_issue("invalid_interpreter", "The game executable's guest loader is not a compatible ELF file.", normalized);
      }
   }
   if (issues.empty()) {
      report["layout_status"] = "complete";
      out.complete = true;
   }
   return out;
}

// ---------------------------------------------------------------- SPK packages

struct SpkPackage {
   SidxHeader header;
   std::vector<SidxRecord> records;
   std::uint64_t sdat = 0;
};

std::vector<SpkPackage> read_spks(const std::filesystem::path& path)
{
   std::ifstream f(path, std::ios::binary);
   if (!f) throw std::runtime_error("cannot open " + u8s(path));
   f.seekg(0, std::ios::end);
   const auto size = static_cast<std::uint64_t>(f.tellg());
   f.seekg(0, std::ios::beg);
   auto read_at = [&](std::uint64_t off, std::uint64_t n) {
      std::vector<std::uint8_t> out(static_cast<std::size_t>(n));
      f.seekg(static_cast<std::streamoff>(off), std::ios::beg);
      f.read(reinterpret_cast<char*>(out.data()), static_cast<std::streamsize>(n));
      out.resize(static_cast<std::size_t>(f.gcount()));
      return out;
   };
   if (size > 512) {
      const auto mbr = read_at(510, 2);
      if (mbr.size() == 2 && mbr[0] == 0x55 && mbr[1] == 0xaa) {
         const auto part = read_at(446, 4 * 16);
         for (int i = 0; i < 4; ++i) {
            const std::uint8_t t = part[16 * i + 4];
            if (t == 0x83 || t == 0x0c || t == 0x0b || t == 0x0f)
               throw std::runtime_error(u8s(path) + " is an SD card image, not a .spk package");
         }
      }
   }
   const auto tail = read_at(size > 16 ? size - 16 : 0, size > 16 ? 16 : size);
   std::string fmt;
   std::uint32_t count = 0;
   std::uint64_t p = 0;
   if (tail.size() >= 8 && std::memcmp(tail.data() + tail.size() - 8, "SEND", 4) == 0) {
      fmt = "SEND";
      count = 1;
      p = 8;
   } else if (tail.size() >= 16 && std::memcmp(tail.data(), "SE64", 4) == 0) {
      fmt = "SE64";
      const auto head = read_at(8, 12);
      count = std::uint32_t(head[8]) | (std::uint32_t(head[9]) << 8) |
         (std::uint32_t(head[10]) << 16) | (std::uint32_t(head[11]) << 24);
      p = 20;
   } else {
      throw std::runtime_error(u8s(path) + " is not a .spk package: expected a SEND or SE64 footer");
   }
   std::vector<SpkPackage> out;
   for (std::uint32_t i = 0; i < count; ++i) {
      const auto blk = read_at(p, 16);
      if (blk.size() < 16 || std::memcmp(blk.data(), "SPK0", 4) != 0)
         throw std::runtime_error("expected SPK0 in package");
      std::uint64_t sub_len = 0, q = 0;
      if (fmt == "SE64") {
         sub_len = 0;
         for (int k = 7; k >= 0; --k) sub_len = (sub_len << 8) | blk[8 + k];
         q = p + 16;
      } else {
         sub_len = std::uint32_t(blk[4]) | (std::uint32_t(blk[5]) << 8) |
            (std::uint32_t(blk[6]) << 16) | (std::uint32_t(blk[7]) << 24);
         q = p + 8;
      }
      const auto data = read_at(q, std::min<std::uint64_t>(sub_len, 64ull << 20));
      SpkPackage pkg;
      std::string err;
      if (!parse_sidx(data, pkg.header, pkg.records, err))
         throw std::runtime_error(err);
      pkg.header.pkg_type = pkg.header.pkg_type;
      pkg.sdat = q + pkg.header.sdat_offset;
      out.push_back(std::move(pkg));
      p = q + sub_len;
   }
   return out;
}

} // namespace

// ---------------------------------------------------------------- public API

Platform detect_platform(const std::filesystem::path& image)
{
   try {
      const auto p = fs::platform(image);
      if (p == "spike3") return Platform::spike3;
      if (p == "spike1") return Platform::spike1;
      return Platform::spike2;
   } catch (...) {
      return Platform::unknown;
   }
}

Result list_partitions(const std::filesystem::path& image, bool)
{
   try {
      static const std::map<std::uint8_t, std::string> names = {
         {0x01, "FAT12"}, {0x04, "FAT16"}, {0x06, "FAT16"}, {0x0e, "FAT16-LBA"},
         {0x0c, "FAT32-LBA"}, {0x0b, "FAT32"}, {0x83, "Linux"}, {0x0f, "Extended"},
         {0xda, "Stern-boot"}};
      for (const auto& p : fs::partitions(image)) {
         std::string note;
         if (p.type == 0x83) {
            auto base = std::make_shared<fs::FileReader>(image);
            if (base->ok() && fs::is_luks2(*base, p.offset()))
               note = "LUKS2 (encrypted — needs --key)";
            else {
               try {
                  auto ext = std::make_shared<fs::Ext>(base, p.offset());
                  note = "ext bs=" + std::to_string(ext->block_size()) + " label=" + ext->label();
               } catch (const std::exception& e) {
                  note = e.what();
               }
            }
         } else if (p.type == 0x01 || p.type == 0x04 || p.type == 0x06 ||
                    p.type == 0x0b || p.type == 0x0c || p.type == 0x0e) {
            try {
               fs::Fat fat(image, p.offset());
               note = "FAT" + std::to_string(fat.bits());
            } catch (const std::exception& e) { note = e.what(); }
         }
         std::cout << "p" << p.number << " type=0x" << std::hex << std::setw(2) << std::setfill('0')
                   << int(p.type) << std::dec << " " << (names.count(p.type) ? names.at(p.type) : "?")
                   << " start=" << p.start_lba << " size=" << (p.sectors * 512 / 1000000.0)
                   << " MB  " << note << "\n";
      }
      return Result::success();
   } catch (const std::exception& e) {
      return Result::failure(e.what());
   }
}

Result inspect_kiki_root(const std::filesystem::path& root,
                         RootInspection& inspection,
                         bool json)
{
   try {
      const auto analysis = analyze_root(root);
      inspection.complete = analysis.complete;
      inspection.layout = analysis.report.value("layout_status", std::string());
      inspection.json_report = analysis.report.dump();
      const auto& id = analysis.report["identity"];
      if (id.contains("game_id")) inspection.game = id["game_id"].get<std::string>();
      if (id.contains("version")) inspection.version = id["version"].get<std::string>();
      if (json) std::cout << inspection.json_report << "\n";
      else {
         std::cout << "root: " << u8s(real_path(root)) << "\n"
                   << "layout: " << inspection.layout << "\n";
         if (!inspection.game.empty()) std::cout << "game: " << inspection.game << " " << inspection.version << "\n";
         for (const auto& i : analysis.report["issues"])
            std::cout << "issue " << i.value("code", std::string()) << ": " << i.value("message", std::string()) << "\n";
      }
      return Result::success();
   } catch (const std::exception& e) {
      return Result::failure(e.what());
   }
}

Result inspect_kiki_library(const std::filesystem::path& root, bool json, int max_depth)
{
   try {
      std::vector<std::filesystem::path> roots;
      std::error_code ec;
      auto consider = [&](const std::filesystem::path& p) {
         if (std::filesystem::is_directory(p / "games", ec) &&
             std::filesystem::is_directory(p / "etc" / "init.d", ec))
            roots.push_back(real_path(p));
      };
      consider(root);
      std::function<void(const std::filesystem::path&, int)> scan = [&](const std::filesystem::path& dir, int depth) {
         if (depth <= 0) return;
         std::error_code e;
         for (const auto& item : std::filesystem::directory_iterator(dir, e)) {
            if (!item.is_directory(e)) continue;
            if (std::filesystem::is_symlink(item.symlink_status())) continue;
            consider(item.path());
            scan(item.path(), depth - 1);
         }
      };
      scan(root, max_depth);
      nlohmann::json report = {{"schema", "kiki-library-inspection/v2"}, {"path", u8s(real_path(root))}, {"roots", nlohmann::json::array()}};
      for (const auto& r : roots) {
         const auto a = analyze_root(r);
         report["roots"].push_back(a.report);
      }
      if (json) std::cout << report.dump() << "\n";
      else for (const auto& r : roots) std::cout << u8s(r) << "\n";
      return Result::success();
   } catch (const std::exception& e) {
      return Result::failure(e.what());
   }
}

Result inspect_kiki_sysroot(const std::filesystem::path& root,
                            const std::string& platform,
                            const std::string& guest_abi,
                            const std::string& interpreter,
                            bool json)
{
   try {
      const auto p = real_path(root);
      nlohmann::json report = {{"schema", "kiki-sysroot-inspection/v1"},
                               {"path", u8s(p)}, {"platform", platform},
                               {"guest_abi", guest_abi}, {"interpreter", interpreter},
                               {"structurally_compatible", false},
                               {"issues", nlohmann::json::array()}};
      auto& issues = report["issues"];
      auto add = [&](const std::string& code, const std::string& msg, const std::string& rel = "") {
         issues.push_back(issue_json(code, msg, rel));
      };
      const std::map<std::string, std::string> platform_abis = {{"spike2", "armhf"}, {"spike3", "aarch64"}};
      if (!platform_abis.count(platform)) {
         add("unsupported_platform", "The selected game has an unsupported platform.");
      } else if (platform_abis.at(platform) != guest_abi) {
         add("platform_abi_mismatch", "The selected game platform and guest ABI disagree.");
      } else if (!std::filesystem::is_directory(p)) {
         add("missing_sysroot", "The selected Stern sysroot is not a directory.");
      } else {
         const auto donor = analyze_root(p);
         report["detected_platform"] = donor.report["runtime"].value("platform", std::string());
         if (!donor.complete)
            add("selected_resource_not_ready", "The selected Stern sysroot inventory contains structural findings.");
         else if (donor.report["runtime"].value("platform", std::string()) != platform)
            add("wrong_platform", "The selected Stern sysroot does not match " + platform);
         std::vector<std::string> required = {"bin", "lib", "usr", "etc/init.d", "data", "connectivity"};
         for (const auto& rel : required) {
            const auto d = p / std::filesystem::u8path(rel);
            std::error_code ec;
            if (std::filesystem::is_directory(d, ec) && !inside_root(p, d))
               add("path_escapes_root", "The required sysroot path resolves outside the selected root.", rel);
            else if (!std::filesystem::is_directory(d, ec))
               add("missing_required_path", "The selected Stern sysroot is missing " + rel + ".", rel);
         }
         if (interpreter.empty()) add("missing_interpreter", "The selected game does not identify its guest loader.");
         else {
            std::string normalized = interpreter;
            std::replace(normalized.begin(), normalized.end(), '\\', '/');
            while (!normalized.empty() && normalized.front() == '/') normalized.erase(0, 1);
            const auto loader = p / std::filesystem::u8path(normalized);
            std::error_code ec;
            if ((normalized == ".." || normalized.rfind("../", 0) == 0))
               add("invalid_interpreter", "The game executable declares a loader outside the sysroot.");
            else if (std::filesystem::is_regular_file(loader, ec) && !inside_root(p, loader))
               add("path_escapes_root", "The guest loader resolves outside the selected root.", normalized);
            else if (!std::filesystem::is_regular_file(loader, ec))
               add("missing_interpreter", "The selected Stern sysroot is missing the game loader.", normalized);
            else if (!guest_loader_matches(loader, guest_abi))
               add("invalid_interpreter", "The selected Stern sysroot game loader is not a compatible ELF file.", normalized);
         }
      }
      report["structurally_compatible"] = issues.empty();
      if (json) std::cout << report.dump() << "\n";
      else std::cout << (issues.empty() ? "compatible" : "incompatible") << "\n";
      return Result::success();
   } catch (const std::exception& e) {
      return Result::failure(e.what());
   }
}

Result plan_kiki_import(const std::filesystem::path& image,
                        const std::filesystem::path& destination,
                        const std::string& raw_cache,
                        const std::string& image_member,
                        const std::string& key_file,
                        bool json)
{
   try {
      nlohmann::json report = {{"schema", "kiki-import-plan/v1"},
                               {"source", u8s(image)},
                               {"destination", u8s(destination)},
                               {"ready", false},
                               {"issues", nlohmann::json::array()}};
      fs::RawImageOptions opts;
      if (!raw_cache.empty()) opts.raw_cache = std::filesystem::u8path(raw_cache);
      opts.image_member = image_member;
      fs::RawImage raw;
      if (!fs::open_raw_image(image, opts, raw)) throw std::runtime_error("cannot open image");
      const auto plat = fs::platform(raw.path);
      report["platform"] = plat;
      if (plat == "spike3") {
         std::vector<std::uint8_t> key;
         if (key_file.empty()) report["issues"].push_back(issue_json("missing_key", "Spike 3 image needs --key FILE."));
         else key = read_file(std::filesystem::u8path(key_file));
         if (!key.empty()) report["key_bytes"] = key.size();
      }
      report["ready"] = report["issues"].empty();
      if (json) std::cout << report.dump() << "\n";
      else std::cout << (report["ready"].get<bool>() ? "ready" : "blocked") << "\n";
      return Result::success();
   } catch (const std::exception& e) {
      return Result::failure(e.what());
   }
}

Result extract_kiki_spike3(const ExtractRequest& request)
{
   try {
      fs::RawImage raw;
      const std::filesystem::path image_path = [&] {
         if (request.image.extension() == ".zip" || request.image.extension() == ".ZIP") {
            fs::RawImageOptions options;
            options.raw_cache = request.raw_cache;
            options.image_member = request.image_member;
            options.temp_dir = request.destination.parent_path();
            options.log = request.log;
            options.progress = request.progress;
            if (!fs::open_raw_image(request.image, options, raw))
               throw std::runtime_error("cannot open card archive");
            return raw.path;
         }
         return request.image;
      }();
      std::vector<std::uint8_t> key = request.key_bytes;
      if (key.empty() && !request.key_file.empty() && request.key_file != "-")
         key = read_file(request.key_file);
      const auto dest = request.destination;
      int root_num = 0, game_num = 0;
      std::unique_ptr<fs::Ext> rootfs, gamefs;
      for (const auto& p : fs::partitions(image_path)) {
         if (p.type != 0x83) continue;
         auto ext = fs::open_partition_ext(image_path, p.start_lba, key.empty() ? nullptr : &key);
         if (!ext) continue;
         if (fs::partition_has_path(*ext, "/etc/init.d")) {
            root_num = p.number;
            rootfs = std::move(ext);
            continue;
         }
         if (fs::partition_has_path(*ext, "/spk/index")) {
            game_num = p.number;
            gamefs = std::move(ext);
         }
      }
      if (!rootfs) throw std::runtime_error("no rootfs partition (with /etc/init.d) found — wrong key, or not a Spike 3 card");
      if (!gamefs) throw std::runtime_error("no game-data partition (with /spk/index) found");
      if (!request.zip_output.empty()) {
         emit_log(request, "Extracting SPIKE 3 card directly into the ROM set");
         Result summary;
         auto progress_cb = [&](double f) {
            if (request.progress) request.progress("Building SPIKE 3 ROM set", f * 0.95);
         };
         const Result built = build_kiki_spike3_zip(std::shared_ptr<fs::Ext>(std::move(rootfs)),
                                                    std::shared_ptr<fs::Ext>(std::move(gamefs)),
                                                    request.zip_output, summary, progress_cb);
         if (!built) return built;
         if (request.progress) request.progress("Finished SPIKE 3 extraction", 1.0);
         return summary;
      }
      std::filesystem::create_directories(dest);
      const std::string title = fs::game_dir(*gamefs);
      emit_log(request, "rootfs  p" + std::to_string(root_num) + " -> " + u8s(dest));
      auto report_progress = [&request](const std::string& stage, double f) {
         if (request.progress) request.progress(stage, f);
      };
      DumpStats root_stats, game_stats;
      const auto games = dest / "games";
      std::thread root_thread([&] {
         root_stats = dump_ext(*rootfs, 2, dest, {"lost+found"}, "",
            [&](std::uint64_t done, std::uint64_t total, std::uint64_t, std::uint64_t) {
               report_progress("Extracting SPIKE 3 root filesystem", total ? double(done) / double(total) : -1.0);
            });
      });
      std::thread game_thread([&] {
         game_stats = dump_ext(*gamefs, 2, games, {"lost+found"}, "",
            [&](std::uint64_t done, std::uint64_t total, std::uint64_t, std::uint64_t) {
               report_progress("Extracting SPIKE 3 game data", total ? double(done) / double(total) : -1.0);
            });
      });
      root_thread.join();
      game_thread.join();
      emit_log(request, "rootfs  p" + std::to_string(root_num) + " -> " + u8s(dest));
      emit_log(request, "          " + std::to_string(root_stats.files) + " files " +
               std::to_string(root_stats.bytes / 1e6) + " MB");
      emit_log(request, "games   p" + std::to_string(game_num) + " -> " + u8s(games));
      emit_log(request, "          " + std::to_string(game_stats.files) + " files " +
               std::to_string(game_stats.bytes / 1e6) + " MB");
      emit_log(request, "materializing mutable state: data, connectivity, tmp, var/tmp");
      report_progress("Materializing SPIKE 3 state", -1.0);
      materialize_state(dest);
      for (const auto& d : {"games", "connectivity", "data", "etc/init.d"})
         std::filesystem::create_directories(join_guest_path(dest, d));
      std::vector<std::string> missing;
      const std::vector<std::string> required_paths = {
         "games", "connectivity", "data", "etc/init.d",
         "games/spk/index", "games/" + title + "/game"};
      for (const auto& r : required_paths) {
         try {
            if (!std::filesystem::exists(join_guest_path(dest, r))) missing.push_back(r);
         } catch (...) {
            missing.push_back(r);
         }
      }
      emit_log(request, "total: " + std::to_string(root_stats.files + game_stats.files) + " files, " +
               std::to_string((root_stats.bytes + game_stats.bytes) / 1e9) + " GB -> " + u8s(dest));
      if (!missing.empty()) {
         std::string list;
         for (const auto& m : missing) list += (list.empty() ? "" : ", ") + m;
         throw std::runtime_error("incomplete Kiki root, missing: " + list);
      }
      emit_log(request, "game_dir=" + title + " platform=spike3");
      return Result::success();
   } catch (const std::exception& e) {
      return Result::failure(e.what());
   }
}


Result extract_kiki_spike2(const ExtractRequest& request)
{
   try {
      const auto image = request.image;
      const auto dest = request.destination;
      int root_num = 0, game_num = 0;
      std::unique_ptr<fs::Ext> rootfs, gamefs;
      int boot_num = 0;
      std::unique_ptr<fs::Fat> bootfs;
      for (const auto& p : fs::partitions(image)) {
         if (p.type == 0x83) {
            auto ext = fs::open_partition_ext(image, p.start_lba);
            if (!ext) continue;
            std::string gd;
            if (fs::partition_has_path(*ext, "/etc/init.d")) {
               root_num = p.number;
               rootfs = std::move(ext);
               continue;
            }
            if (fs::find_game_dir(*ext, gd)) {
               game_num = p.number;
               gamefs = std::move(ext);
            }
         } else if (p.type == 0x01 || p.type == 0x04 || p.type == 0x06 ||
                    p.type == 0x0b || p.type == 0x0c || p.type == 0x0e) {
            try {
               auto fat = std::make_unique<fs::Fat>(image, p.offset());
               for (const auto& e : fat->readdir()) {
                  if (!e.directory && lower(e.name) == "zimage") {
                     boot_num = p.number;
                     bootfs = std::move(fat);
                     break;
                  }
               }
               if (bootfs) break;
            } catch (...) {
            }
         }
      }
      if (!rootfs) throw std::runtime_error("no rootfs partition (with /etc/init.d) found");
      if (!gamefs) throw std::runtime_error("no game-data partition found");
      if (!bootfs) throw std::runtime_error("no FAT boot partition (with zImage) found");
      const std::string title = fs::game_dir(*gamefs);
      emit_log(request, "rootfs  p" + std::to_string(root_num) + " -> " + u8s(dest));
      auto report_progress = [&request](const std::string& stage, double f) {
         if (request.progress) request.progress(stage, f);
      };
      const auto rs = dump_ext(*rootfs, 2, dest, {"lost+found"}, "",
         [&](std::uint64_t done, std::uint64_t total, std::uint64_t, std::uint64_t) {
            report_progress("Extracting SPIKE 2 root filesystem", total ? double(done) / double(total) : -1.0);
         });
      emit_log(request, "          " + std::to_string(rs.files) + " files " + std::to_string(rs.bytes / 1e6) + " MB");
      emit_log(request, "games   p" + std::to_string(game_num) + " -> " + u8s(dest / "games"));
      const auto gs = dump_ext(*gamefs, 2, dest / "games", {"lost+found"}, "",
         [&](std::uint64_t done, std::uint64_t total, std::uint64_t, std::uint64_t) {
            report_progress("Extracting SPIKE 2 game data", total ? double(done) / double(total) : -1.0);
         });
      emit_log(request, "          " + std::to_string(gs.files) + " files " + std::to_string(gs.bytes / 1e6) + " MB");
      const auto boot = dest / "mnt" / "boot";
      emit_log(request, "boot    p" + std::to_string(boot_num) + " -> " + u8s(boot));
      const auto bs = dump_fat(*bootfs, boot, {{"zimage", "zImage"}});
      emit_log(request, "          " + std::to_string(bs.files) + " files " + std::to_string(bs.bytes / 1e6) + " MB");
      materialize_state(dest);
      for (const auto& d : {"games", "connectivity", "data"})
         std::filesystem::create_directories(join_guest_path(dest, d));
      const std::vector<std::string> required = {
         "games", "connectivity", "data", "etc/init.d",
         "games/spk/index", "games/" + title + "/game", "mnt/boot/zImage"};
      std::vector<std::string> missing;
      for (const auto& r : required) {
         try {
            if (!std::filesystem::exists(join_guest_path(dest, r))) missing.push_back(r);
         } catch (...) { missing.push_back(r); }
      }
      emit_log(request, "total: " + std::to_string(rs.files + gs.files + bs.files) + " files, " +
               std::to_string((rs.bytes + gs.bytes + bs.bytes) / 1e9) + " GB -> " + u8s(dest));
      if (!missing.empty()) {
         std::string list;
         for (const auto& m : missing) list += (list.empty() ? "" : ", ") + m;
         throw std::runtime_error("incomplete Kiki root, missing: " + list);
      }
      emit_log(request, "game_dir=" + title + " platform=spike2");
      return Result::success();
   } catch (const std::exception& e) {
      return Result::failure(e.what());
   }
}

Result extract_partitions(const ExtractRequest& request)
{
   try {
      const auto dest = request.destination;
      std::filesystem::create_directories(dest);
      std::vector<std::uint8_t> key;
      if (!request.key_file.empty() && request.key_file != "-")
         key = read_file(request.key_file);
      const auto plat = fs::platform(request.image);
      if (plat == "spike3" && key.empty())
         return Result::failure("this is a Spike 3 (encrypted) card — pass the LUKS key with --key FILE");
      std::uint64_t files = 0, bytes = 0;
      for (const auto& p : fs::partitions(request.image)) {
         if (p.type == 0x05 || p.type == 0x0f) continue;
         try {
            if (p.type == 0x01 || p.type == 0x04 || p.type == 0x06 ||
                p.type == 0x0b || p.type == 0x0c || p.type == 0x0e) {
               fs::Fat fat(request.image, p.offset());
               const auto sub = dest / "boot";
               std::cout << "  p" << p.number << " boot\n";
               dump_fat(fat, sub);
            } else {
               auto ext = fs::open_partition_ext(request.image, p.start_lba,
                                                 key.empty() ? nullptr : &key);
               if (!ext) throw std::runtime_error("not ext (or locked)");
               std::string role = fs::partition_has_path(*ext, "/etc/init.d") ? "rootfs" : "";
               if (role.empty()) {
                  std::string gd;
                  role = fs::find_game_dir(*ext, gd) ? "data" : ("p" + std::to_string(p.number));
               }
               const auto sub = dest / role;
               const auto st = dump_ext(*ext, 2, sub);
               if (!st.files) {
                  std::error_code ec;
                  std::filesystem::remove_all(sub, ec);
                  std::cout << "  p" << p.number << " empty\n";
                  continue;
               }
               std::cout << "  p" << p.number << " " << role << " " << st.files
                         << " files " << (st.bytes / 1e6) << " MB\n";
               files += st.files;
               bytes += st.bytes;
            }
         } catch (const std::exception& e) {
            std::cout << "  p" << p.number << " skipped (" << e.what() << ")\n";
         }
      }
      std::cout << "total: " << files << " files, " << (bytes / 1e9) << " GB -> " << u8s(dest) << "\n";
      return Result::success();
   } catch (const std::exception& e) {
      return Result::failure(e.what());
   }
}

Result relink_kiki_root(const std::filesystem::path& root,
                        const std::filesystem::path& old_root,
                        const std::filesystem::path& new_root)
{
   return win::relink_kiki_root(root, old_root, new_root);
}

Result spk_list(const std::filesystem::path& package)
{
   try {
      const auto pkgs = read_spks(package);
      for (const auto& pkg : pkgs) {
         std::cout << "# " << pkg.header.name << " version=" << pkg.header.version
                   << " type=" << pkg.header.pkg_type << " files=" << pkg.records.size() << "\n";
         for (const auto& r : pkg.records)
            std::cout << r.path << " " << r.size << " " << r.offset << " " << r.hmac_sha1 << "\n";
      }
      return Result::success();
   } catch (const std::exception& e) {
      return Result::failure(e.what());
   }
}

Result spk_extract(const std::filesystem::path& package, const std::filesystem::path& destination)
{
   try {
      const auto pkgs = read_spks(package);
      std::ifstream f(package, std::ios::binary);
      if (!f) return Result::failure("cannot open package");
      for (const auto& pkg : pkgs) {
         for (const auto& r : pkg.records) {
            std::vector<std::uint8_t> body(static_cast<std::size_t>(r.size));
            f.seekg(static_cast<std::streamoff>(pkg.sdat + r.offset), std::ios::beg);
            f.read(reinterpret_cast<char*>(body.data()), static_cast<std::streamsize>(r.size));
            body.resize(static_cast<std::size_t>(f.gcount()));
            const auto target = join_guest_path(destination, r.path);
            if (!write_all(target, body.data(), body.size()))
               throw std::runtime_error("cannot write " + u8s(target));
         }
      }
      return Result::success();
   } catch (const std::exception& e) {
      return Result::failure(e.what());
   }
}


Result list_dir(const std::filesystem::path& image, int part,
                const std::string& guest_path, bool tree,
                const std::filesystem::path& key_file)
{
   try {
      std::vector<std::uint8_t> key;
      if (!key_file.empty()) key = read_file(key_file);
      for (const auto& p : fs::partitions(image)) {
         if (p.number != part) continue;
         if (p.type == 0x01 || p.type == 0x04 || p.type == 0x06 ||
             p.type == 0x0b || p.type == 0x0c || p.type == 0x0e) {
            fs::Fat fat(image, p.offset());
            for (const auto& e : fat.readdir())
               std::cout << (e.directory ? 'd' : 'f') << " " << e.size << " " << e.name << "\n";
            return Result::success();
         }
         auto ext = fs::open_partition_ext(image, p.start_lba, key.empty() ? nullptr : &key);
         if (!ext) return Result::failure("cannot open partition or wrong key");
         const auto ino = ext->resolve(guest_path);
         if (!tree) {
            for (const auto& e : ext->readdir(ino)) {
               const auto [mode, size] = ext->stat(e.inode);
               (void)mode;
               char kind = e.type == 1 ? 'f' : (e.type == 2 ? 'd' : (e.type == 7 ? 'l' : '?'));
               std::cout << kind << " " << size << " " << e.name;
               if (e.type == 7) std::cout << " -> " << ext->readlink(e.inode);
               std::cout << "\n";
            }
         } else {
            std::function<void(std::uint32_t, const std::string&)> walk =
               [&](std::uint32_t in, const std::string& prefix) {
                  for (const auto& e : ext->readdir(in)) {
                     const auto path = prefix + "/" + e.name;
                     const auto [mode, size] = ext->stat(e.inode);
                     (void)mode;
                     std::cout << (e.type == 2 ? 'd' : (e.type == 7 ? 'l' : 'f'))
                               << " " << size << " " << path << "\n";
                     if (e.type == 2) walk(e.inode, path);
                  }
               };
            walk(ino, guest_path == "/" ? "" : guest_path);
         }
         return Result::success();
      }
      return Result::failure("no such partition: " + std::to_string(part));
   } catch (const std::exception& e) {
      return Result::failure(e.what());
   }
}

Result cat_file(const std::filesystem::path& image, int part,
                const std::string& guest_path,
                const std::filesystem::path& key_file)
{
   try {
      std::vector<std::uint8_t> key;
      if (!key_file.empty()) key = read_file(key_file);
      for (const auto& p : fs::partitions(image)) {
         if (p.number != part) continue;
         if (p.type == 0x01 || p.type == 0x04 || p.type == 0x06 ||
             p.type == 0x0b || p.type == 0x0c || p.type == 0x0e) {
            fs::Fat fat(image, p.offset());
            const auto slash = guest_path.find_last_of('/');
            const std::string leaf = slash == std::string::npos ? guest_path : guest_path.substr(slash + 1);
            for (const auto& e : fat.readdir()) {
               if (e.directory || e.name != leaf) continue;
               if (e.size) fat.read_to(e.first_cluster, e.size, stdout);
               return Result::success();
            }
            return Result::failure("not found: " + guest_path);
         }
         auto ext = fs::open_partition_ext(image, p.start_lba, key.empty() ? nullptr : &key);
         if (!ext) return Result::failure("cannot open partition or wrong key");
         const auto ino = ext->resolve(guest_path);
         const auto data = ext->read(ino);
         std::fwrite(data.data(), 1, data.size(), stdout);
         return Result::success();
      }
      return Result::failure("no such partition: " + std::to_string(part));
   } catch (const std::exception& e) {
      return Result::failure(e.what());
   }
}

Result dump_partition(const std::filesystem::path& image, int part,
                      const std::string& guest_path,
                      const std::filesystem::path& destination,
                      const std::filesystem::path& key_file)
{
   try {
      std::vector<std::uint8_t> key;
      if (!key_file.empty()) key = read_file(key_file);
      for (const auto& p : fs::partitions(image)) {
         if (p.number != part) continue;
         if (p.type == 0x01 || p.type == 0x04 || p.type == 0x06 ||
             p.type == 0x0b || p.type == 0x0c || p.type == 0x0e) {
            fs::Fat fat(image, p.offset());
            dump_fat(fat, destination);
            return Result::success();
         }
         auto ext = fs::open_partition_ext(image, p.start_lba, key.empty() ? nullptr : &key);
         if (!ext) return Result::failure("cannot open partition or wrong key");
         const auto ino = ext->resolve(guest_path);
         const auto stats = dump_ext(*ext, ino, destination, {}, guest_path == "/" ? "" : guest_path);
         std::cout << "extracted " << stats.files << " files, " << (stats.bytes / 1e6)
                   << " MB -> " << u8s(destination) << "\n";
         return Result::success();
      }
      return Result::failure("no such partition: " + std::to_string(part));
   } catch (const std::exception& e) {
      return Result::failure(e.what());
   }
}

Result sidx_command(const std::filesystem::path& image,
                    const std::string& index_file, bool verify, int limit)
{
   try {
      std::vector<std::uint8_t> blob;
      std::string name;
      if (!index_file.empty()) blob = read_file(index_file);
      else {
         for (const auto& p : fs::partitions(image)) {
            if (p.type != 0x83) continue;
            auto ext = fs::open_partition_ext(image, p.start_lba);
            if (!ext) continue;
            if (!fs::partition_has_path(*ext, "/spk/index")) continue;
            for (const auto& e : ext->readdir(ext->resolve("/spk/index"))) {
               if (e.type == 1 && e.name.size() >= 5 &&
                   e.name.compare(e.name.size() - 5, 5, ".sidx") == 0) {
                  name = e.name;
                  blob = ext->read(e.inode);
                  break;
               }
            }
            if (!blob.empty()) break;
         }
      }
      if (blob.empty()) return Result::failure("no .sidx found");
      SidxHeader hdr;
      std::vector<SidxRecord> recs;
      std::string err;
      if (!parse_sidx(blob, hdr, recs, err)) return Result::failure(err);
      std::cout << "# index: " << name << "\n";
      std::cout << "# " << hdr.name << " version=" << hdr.version << " type=" << hdr.pkg_type
                << " files=" << hdr.count << "\n";
      if (!verify) {
         for (const auto& r : recs)
            std::cout << r.path << " " << r.size << " 0x" << std::hex << r.offset << std::dec
                      << " " << r.md5 << "\n";
         return Result::success();
      }
      int checked = 0, bad = 0;
      auto ext = std::unique_ptr<fs::Ext>();
      for (const auto& p : fs::partitions(image)) {
         if (p.type != 0x83) continue;
         auto e = fs::open_partition_ext(image, p.start_lba);
         if (!e) continue;
         std::string gd;
         if (fs::find_game_dir(*e, gd)) { ext = std::move(e); break; }
      }
      if (!ext) return Result::failure("no game partition");
      for (const auto& r : recs) {
         if (limit > 0 && checked >= limit) break;
         ++checked;
         try {
            const auto ino = ext->resolve("/" + r.path);
            const auto [mode, size] = ext->stat(ino);
            (void)mode;
            if (size != r.size) { std::cout << "SIZE " << r.path << "\n"; ++bad; continue; }
            if (ext->md5(ino) != r.md5) { std::cout << "MD5 " << r.path << "\n"; ++bad; continue; }
            const auto data = ext->read(ino);
            const auto mac = hash::hmac_sha1(kHmacKey, data.data(), data.size());
            if (hash::hex(std::span<const std::uint8_t>(mac)) != r.hmac_sha1) {
               std::cout << "HMAC " << r.path << "\n"; ++bad; continue;
            }
         } catch (const std::exception&) {
            std::cout << "MISSING " << r.path << "\n";
            ++bad;
         }
      }
      std::cout << "verified " << (checked - bad) << " files, " << bad << " bad\n";
      return Result::success();
   } catch (const std::exception& e) {
      return Result::failure(e.what());
   }
}

Result imgbin_command(const std::filesystem::path& image,
                      const std::string& bin_file, bool strings)
{
   try {
      std::vector<std::uint8_t> head;
      if (!bin_file.empty()) head = read_file(bin_file, 1 << 21);
      else {
         for (const auto& p : fs::partitions(image)) {
            if (p.type != 0x83) continue;
            auto ext = fs::open_partition_ext(image, p.start_lba);
            if (!ext) continue;
            std::string gd;
            if (!fs::find_game_dir(*ext, gd)) continue;
            const auto ino = ext->resolve("/" + gd + "/image.bin");
            head = ext->read_head(ino, 1 << 21);
            break;
         }
      }
      if (head.empty()) return Result::failure("image.bin not found");
      if (head.size() < 16 || std::all_of(head.begin(), head.begin() + 16, [](std::uint8_t c) { return c == 0xff; }))
         return Result::failure("image.bin is not the Spike 2 container format");
      auto u64 = [&](std::size_t o) {
         std::uint64_t v = 0;
         for (int i = 7; i >= 0; --i) v = (v << 8) | (o + i < head.size() ? head[o + i] : 0);
         return v;
      };
      auto u32 = [&](std::size_t o) {
         return std::uint32_t(u64(o) & 0xffffffffu);
      };
      std::cout << "image.bin container\n";
      std::cout << "  header             " << u64(0x00) << "\n";
      std::cout << "  strings_start      " << u64(0x08) << "\n";
      std::cout << "  offsets_start      " << u64(0x18) << "\n";
      std::cout << "  records_start      " << u64(0x20) << "\n";
      std::cout << "  ids_start          " << u64(0x28) << "\n";
      std::cout << "  n_records          " << u32(0x50) << "\n";
      std::cout << "  n_offsets          " << u32(0x54) << "\n";
      if (strings) {
         std::size_t p = static_cast<std::size_t>(u64(0x08) + 8);
         while (p < head.size()) {
            const auto end = std::find(head.begin() + static_cast<std::ptrdiff_t>(p), head.end(), 0);
            if (end == head.end()) break;
            const std::string s(reinterpret_cast<const char*>(head.data() + p),
                                static_cast<std::size_t>(end - (head.begin() + static_cast<std::ptrdiff_t>(p))));
            if (!s.empty() && !std::all_of(s.begin(), s.end(), [](unsigned char c) { return (c >= 32 && c < 127) || c == 9 || c == 10 || c == 13; }))
               break;
            std::cout << s << "\n";
            p = static_cast<std::size_t>(end - head.begin()) + 1;
         }
      }
      return Result::success();
   } catch (const std::exception& e) {
      return Result::failure(e.what());
   }
}

} // namespace spike3::extract::image
