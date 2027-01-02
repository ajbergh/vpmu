#include "spike_extract_direct.hpp"

#include "spike_extract_hash.hpp"
#include "spike_extract_zip.hpp"

#include <algorithm>
#include <map>
#include <set>
#include <stdexcept>

namespace spike3::extract::image {

namespace {

std::string join_guest(const std::string& base, const std::string& name)
{
   if (base == "/" || base.empty()) return "/" + name;
   return base + "/" + name;
}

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

std::string dirname_guest(const std::string& path)
{
   const auto slash = path.find_last_of('/');
   return slash == std::string::npos ? "" : path.substr(0, slash);
}

struct VirtualNode
{
   std::shared_ptr<fs::Ext> fs;
   std::uint32_t ino = 0;
   std::string path;
};

class Collector
{
public:
   Collector(std::shared_ptr<fs::Ext> root, std::shared_ptr<fs::Ext> game)
      : _root(std::move(root)), _game(std::move(game)) {}

   bool resolve(const std::string& raw, VirtualNode& out, int depth = 0)
   {
      if (depth > 32) return false;
      const std::string path = normalize_guest(raw);
      std::vector<std::string> parts;
      std::size_t start = 0;
      while (start < path.size()) {
         while (start < path.size() && path[start] == '/') ++start;
         if (start >= path.size()) break;
         const auto end = path.find('/', start);
         parts.push_back(path.substr(start, end == std::string::npos ? std::string::npos : end - start));
         if (end == std::string::npos) break;
         start = end + 1;
      }
      std::shared_ptr<fs::Ext> cur = _root;
      std::uint32_t ino = 2;
      std::string norm = "/";
      for (std::size_t i = 0; i < parts.size(); ++i) {
         const std::string& part = parts[i];
         if (norm == "/" && part == "games" && cur == _root) {
            cur = _game;
            ino = 2;
            norm = "/games";
            continue;
         }
         bool found = false;
         for (const auto& e : cur->readdir(ino)) {
            if (e.name != part) continue;
            found = true;
            const auto [mode, size] = cur->stat(e.inode);
            (void)size;
            if ((mode & 0xf000) == 0xa000) {
               std::string target = cur->readlink(e.inode);
               std::string next = target;
               if (target.empty() || target[0] != '/')
                  next = join_guest(dirname_guest(norm), target);
               else next = target;
               for (std::size_t j = i + 1; j < parts.size(); ++j)
                  next = join_guest(next, parts[j]);
               return resolve(normalize_guest(next), out, depth + 1);
            }
            ino = e.inode;
            norm = join_guest(norm, part);
            break;
         }
         if (!found) return false;
      }
      out.fs = cur;
      out.ino = ino;
      out.path = norm;
      return true;
   }

   bool collect(std::vector<ZipStreamEntry>& entries, std::string& title)
   {
      std::set<std::pair<std::uintptr_t, std::uint32_t>> ancestors;
      if (_game) {
         ancestors.insert({reinterpret_cast<std::uintptr_t>(_game.get()), 2});
         walk(_game, 2, "/games", ancestors, entries);
      }
      ancestors.clear();
      ancestors.insert({reinterpret_cast<std::uintptr_t>(_root.get()), 2});
      walk(_root, 2, "/", ancestors, entries);
      title = fs::game_dir(*_game);
      // find the game executable for the digest
      VirtualNode game;
      if (resolve("/games/" + title + "/game", game)) {
         hash::Sha256 sha;
         game.fs->stream(game.ino, [&](const std::uint8_t* p, std::size_t n) { sha.update(p, n); });
         _digest = sha.hex_finish();
      }
      // The game partition is mounted over rootfs /games. Keep it first so a stable
      // duplicate merge preserves the mounted game's real entries over rootfs aliases.
      std::stable_sort(entries.begin(), entries.end(), [](const ZipStreamEntry& a, const ZipStreamEntry& b) {
         return a.name < b.name;
      });
      entries.erase(std::unique(entries.begin(), entries.end(), [](const ZipStreamEntry& a, const ZipStreamEntry& b) {
         return a.name == b.name;
      }), entries.end());
      return !entries.empty();
   }

   const std::string& digest() const { return _digest; }

private:
   void add_file(const std::string& name, const std::shared_ptr<fs::Ext>& ext,
                 std::uint32_t ino, std::uint64_t size, std::vector<ZipStreamEntry>& entries)
   {
      ZipStreamEntry entry;
      entry.name = !name.empty() && name.front() == '/' ? name.substr(1) : name;
      entry.size = size;
      auto hold = ext;
      entry.read = [hold, ino](const std::function<void(const std::uint8_t*, std::size_t)>& emit) {
         hold->stream(ino, emit);
      };
      entries.push_back(std::move(entry));
   }

   void walk(const std::shared_ptr<fs::Ext>& ext, std::uint32_t ino, const std::string& prefix,
             std::set<std::pair<std::uintptr_t, std::uint32_t>>& ancestors,
             std::vector<ZipStreamEntry>& entries)
   {
      bool any = false;
      for (const auto& e : ext->readdir(ino)) {
         const std::string path = join_guest(prefix, e.name);
         const auto [mode, size] = ext->stat(e.inode);
         const std::uint16_t type = mode & 0xf000;
         if (type == 0x4000) {
            const auto key = std::make_pair(reinterpret_cast<std::uintptr_t>(ext.get()), e.inode);
            if (ancestors.count(key)) continue;
            ancestors.insert(key);
            walk(ext, e.inode, path, ancestors, entries);
            ancestors.erase(key);
            any = true;
         } else if (type == 0xa000) {
            VirtualNode resolved;
            const std::string target = ext->readlink(e.inode);
            const std::string next = !target.empty() && target.front() == '/'
               ? target : join_guest(dirname_guest(path), target);
            if (!resolve(normalize_guest(next), resolved)) continue;
            const auto [rmode, rsize] = resolved.fs->stat(resolved.ino);
            if ((rmode & 0xf000) == 0x4000) {
               const auto key = std::make_pair(reinterpret_cast<std::uintptr_t>(resolved.fs.get()), resolved.ino);
               if (ancestors.count(key)) continue;
               ancestors.insert(key);
               walk(resolved.fs, resolved.ino, path, ancestors, entries);
               ancestors.erase(key);
               any = true;
            } else if ((rmode & 0xf000) == 0x8000) {
               add_file(path, resolved.fs, resolved.ino, rsize, entries);
               any = true;
            }
         } else if (type == 0x8000) {
            add_file(path, ext, e.inode, size, entries);
            any = true;
         }
      }
      if (!any && prefix != "/") {
         ZipStreamEntry dir;
         const std::string relative = !prefix.empty() && prefix.front() == '/' ? prefix.substr(1) : prefix;
         dir.name = relative + "/";
         dir.size = 0;
         entries.push_back(std::move(dir));
      }
   }

   std::shared_ptr<fs::Ext> _root, _game;
   std::string _digest;
};

} // namespace

Result build_kiki_spike3_zip(const std::shared_ptr<fs::Ext>& rootfs,
                             const std::shared_ptr<fs::Ext>& gamefs,
                             const std::filesystem::path& target,
                             Result& summary,
                             const std::function<void(double)>& progress)
{
   try {
      Collector collector(rootfs, gamefs);
      std::vector<ZipStreamEntry> entries;
      std::string title;
      if (!collector.collect(entries, title))
         return Result::failure("the SPIKE 3 filesystem has no files");
      summary.game_folder = title;
      summary.game_sha256 = collector.digest();
      summary.has_loader = false;
      for (const auto& e : entries) {
         if (e.name == "lib/ld-linux-aarch64.so.1" || e.name == "lib64/ld-linux-aarch64.so.1") {
            summary.has_loader = true;
            break;
         }
      }
      const Result written = write_stored_zip(target, entries, progress);
      if (!written) return written;
      summary.ok = true;
      return summary;
   } catch (const std::exception& e) {
      return Result::failure(e.what());
   }
}

} // namespace spike3::extract::image
