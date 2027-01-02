#include "spike_extract_filesystem.hpp"

#include "spike_extract_crypto.hpp"
#include "spike_extract_hash.hpp"

#include "nlohmann/json.hpp"
#include "zlib.h"

#include <algorithm>
#include <chrono>
#include <tuple>
#include <array>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <system_error>
#include <unordered_map>

#ifdef _WIN32
#include <windows.h>
#include <winioctl.h>
#endif

namespace spike3::extract::fs {

namespace {

std::uint16_t le16(const std::uint8_t* p)
{
   return std::uint16_t(p[0] | (std::uint16_t(p[1]) << 8));
}

std::uint32_t le32(const std::uint8_t* p)
{
   return std::uint32_t(p[0]) | (std::uint32_t(p[1]) << 8) | (std::uint32_t(p[2]) << 16) |
      (std::uint32_t(p[3]) << 24);
}

std::uint64_t le64(const std::uint8_t* p)
{
   std::uint64_t v = 0;
   for (int i = 7; i >= 0; --i) v = (v << 8) | p[i];
   return v;
}

std::uint16_t be16(const std::uint8_t* p)
{
   return std::uint16_t((std::uint16_t(p[0]) << 8) | p[1]);
}

std::uint64_t be64(const std::uint8_t* p)
{
   std::uint64_t v = 0;
   for (int i = 0; i < 8; ++i) v = (v << 8) | p[i];
   return v;
}

bool seek_file(std::FILE* f, std::uint64_t pos)
{
#ifdef _WIN32
   return _fseeki64(f, static_cast<__int64>(pos), SEEK_SET) == 0;
#else
   return fseeko(f, static_cast<off_t>(pos), SEEK_SET) == 0;
#endif
}

std::string lower(std::string s)
{
   std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return char(std::tolower(c)); });
   return s;
}

std::string basename_u8(const std::filesystem::path& p)
{
   return u8s(p.filename());
}

// ---------------------------------------------------------------- ZIP

struct ZipMember {
   std::string name;
   std::uint16_t method = 0;
   std::uint32_t crc = 0;
   std::uint64_t compressed = 0;
   std::uint64_t uncompressed = 0;
   std::uint64_t local_offset = 0;
};

class ZipFile {
public:
   explicit ZipFile(const std::filesystem::path& path) : _reader(path)
   {
      if (!_reader.ok())
         throw std::runtime_error("cannot open " + u8s(path));
      load_directory();
   }

   std::vector<std::string> disk_image_members() const
   {
      std::vector<std::string> out;
      for (const auto& m : _members) {
         std::string normalized = m.name;
         std::replace(normalized.begin(), normalized.end(), '\\', '/');
         std::vector<std::string> parts;
         std::size_t start = 0;
         while (start <= normalized.size()) {
            const auto end = normalized.find('/', start);
            const auto part = normalized.substr(start, end == std::string::npos ? std::string::npos : end - start);
            if (!part.empty()) parts.push_back(part);
            if (end == std::string::npos) break;
            start = end + 1;
         }
         bool skip = false;
         for (const auto& part : parts)
            if (part == "__MACOSX") skip = true;
         if (!parts.empty() && parts.back().rfind("._", 0) == 0) skip = true;
         const std::string lname = lower(normalized);
         if (!skip && (lname.size() >= 4 &&
                       (lname.compare(lname.size() - 4, 4, ".raw") == 0 ||
                        lname.compare(lname.size() - 4, 4, ".iso") == 0)))
            out.push_back(m.name);
      }
      return out;
   }

   const ZipMember* find(const std::string& name) const
   {
      for (const auto& m : _members)
         if (m.name == name) return &m;
      return nullptr;
   }

   void decompress(const ZipMember& member, const std::filesystem::path& target,
                   const std::function<void(std::uint64_t, std::uint64_t)>& progress = {})
   {
      const auto local = _reader.pread(member.local_offset, 30);
      if (local.size() < 30 || le32(local.data()) != 0x04034b50)
         throw std::runtime_error("zip local header is damaged");
      const std::uint16_t name_len = le16(local.data() + 26);
      const std::uint16_t extra_len = le16(local.data() + 28);
      const std::uint64_t data_at = member.local_offset + 30 + name_len + extra_len;

#ifdef _WIN32
      {
         HANDLE h = CreateFileW(target.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS,
                                FILE_ATTRIBUTE_NORMAL, nullptr);
         if (h != INVALID_HANDLE_VALUE) {
            DWORD returned = 0;
            DeviceIoControl(h, FSCTL_SET_SPARSE, nullptr, 0, nullptr, 0, &returned, nullptr);
            CloseHandle(h);
         }
      }
#endif
      std::ofstream out(target, std::ios::binary | std::ios::trunc);
      if (!out) throw std::runtime_error("cannot write " + u8s(target));
      const std::uint64_t total = member.uncompressed;
      std::uint64_t done = 0;
      std::uint32_t actual_crc = crc32(0, nullptr, 0);
      const auto read_chunk = [&](std::uint64_t pos, std::size_t n) {
         return _reader.pread(pos, n);
      };
      const auto write_output = [&](const std::uint8_t* data, std::size_t n) {
         if (static_cast<std::uint64_t>(n) > total - done)
            throw std::runtime_error("zip member expands past its declared size");
         actual_crc = crc32(actual_crc, data, static_cast<uInt>(n));
         if (std::all_of(data, data + n, [](std::uint8_t b) { return b == 0; })) {
            out.seekp(static_cast<std::streamoff>(n), std::ios::cur);
         } else {
            out.write(reinterpret_cast<const char*>(data), static_cast<std::streamsize>(n));
         }
         if (!out)
            throw std::runtime_error("cannot write " + u8s(target));
         done += n;
         if (progress) progress(done, total);
      };
      if (member.method == 0) {
         if (member.compressed != member.uncompressed)
            throw std::runtime_error("stored zip member size is damaged");
         std::uint64_t at = 0;
         while (at < member.compressed) {
            const std::size_t n = static_cast<std::size_t>(std::min<std::uint64_t>(16u << 20, member.compressed - at));
            const auto chunk = read_chunk(data_at + at, n);
            if (chunk.size() != n) throw std::runtime_error("zip member is truncated");
            write_output(chunk.data(), chunk.size());
            at += n;
         }
      } else if (member.method == 8) {
         z_stream zs{};
         if (inflateInit2(&zs, -15) != Z_OK)
            throw std::runtime_error("zlib inflate initialization failed");
         struct InflateGuard
         {
            z_stream* stream;
            ~InflateGuard() { inflateEnd(stream); }
         } inflate_guard{&zs};
         std::vector<std::uint8_t> in(1 << 20), outbuf(1 << 20);
         std::uint64_t compressed_at = 0;
         int status = Z_OK;
         while (status != Z_STREAM_END) {
            if (zs.avail_in == 0 && compressed_at < member.compressed) {
               const std::size_t n = static_cast<std::size_t>(
                  std::min<std::uint64_t>(in.size(), member.compressed - compressed_at));
               const auto chunk = read_chunk(data_at + compressed_at, n);
               if (chunk.size() != n) {
                  throw std::runtime_error("zip member is truncated");
               }
               in = chunk;
               zs.next_in = in.data();
               zs.avail_in = static_cast<uInt>(in.size());
               compressed_at += n;
            }
            zs.next_out = outbuf.data();
            const auto output_limit = std::min<std::uint64_t>(
               outbuf.size(), total - done + static_cast<std::uint64_t>(done == total));
            zs.avail_out = static_cast<uInt>(output_limit);
            status = inflate(&zs, Z_NO_FLUSH);
            if (status != Z_OK && status != Z_STREAM_END)
               throw std::runtime_error("zip deflate stream is damaged");
            const std::size_t got = static_cast<std::size_t>(output_limit) - zs.avail_out;
            if (got) write_output(outbuf.data(), got);
            if (status == Z_OK && zs.avail_in == 0 && compressed_at >= member.compressed &&
                zs.avail_out != 0)
               throw std::runtime_error("zip deflate stream ended early");
         }
         if (compressed_at != member.compressed || zs.avail_in != 0)
            throw std::runtime_error("zip deflate member has trailing data");
      } else {
         throw std::runtime_error("zip compression method is not supported");
      }
      if (done != total)
         throw std::runtime_error("zip member size mismatch");
      if (actual_crc != member.crc)
         throw std::runtime_error("zip member CRC mismatch");
      out.close();
      if (!out)
         throw std::runtime_error("closing " + u8s(target) + " failed");
      {
         // Sparse holes are logically zero; set the final length.
         std::error_code ec;
         std::filesystem::resize_file(target, total, ec);
         if (ec) throw std::runtime_error("cannot set extracted image size");
      }
   }

private:
   void load_directory()
   {
      const std::uint64_t size = _reader.size();
      const std::size_t scan = static_cast<std::size_t>(std::min<std::uint64_t>(size, 65557));
      auto tail = _reader.pread(size - scan, scan);
      std::size_t eocd = std::string::npos;
      for (std::size_t i = tail.size(); i >= 4; --i) {
         if (tail[i - 4] == 0x50 && tail[i - 3] == 0x4b && tail[i - 2] == 0x05 && tail[i - 1] == 0x06) {
            eocd = i - 4;
            break;
         }
      }
      if (eocd == std::string::npos)
         throw std::runtime_error("not a zip archive");
      const std::uint16_t entries16 = le16(tail.data() + eocd + 10);
      const std::uint32_t cd_size32 = le32(tail.data() + eocd + 12);
      const std::uint32_t cd_off32 = le32(tail.data() + eocd + 16);
      std::uint64_t entries = entries16;
      std::uint64_t cd_size = cd_size32;
      std::uint64_t cd_off = cd_off32;
      if (entries16 == 0xffff || cd_size32 == 0xffffffffu || cd_off32 == 0xffffffffu) {
         // ZIP64 locator is immediately before EOCD.
         const std::uint64_t locator_at = size - scan + eocd - 20;
         if (eocd >= 20) {
            const auto loc = _reader.pread(locator_at, 20);
            if (loc.size() == 20 && le32(loc.data()) == 0x07064b50) {
               const std::uint64_t z64_at = le64(loc.data() + 8);
               const auto z = _reader.pread(z64_at, 56);
               if (z.size() == 56 && le32(z.data()) == 0x06064b50) {
                  entries = le64(z.data() + 32);
                  cd_size = le64(z.data() + 40);
                  cd_off = le64(z.data() + 48);
               }
            }
         }
      }
      if (cd_off + cd_size > size)
         throw std::runtime_error("zip central directory is damaged");
      const auto cd = _reader.pread(cd_off, static_cast<std::size_t>(cd_size));
      std::size_t p = 0;
      for (std::uint64_t i = 0; i < entries && p + 46 <= cd.size(); ++i) {
         if (le32(cd.data() + p) != 0x02014b50) break;
         ZipMember m;
         m.method = le16(cd.data() + p + 10);
         m.crc = le32(cd.data() + p + 16);
         m.compressed = le32(cd.data() + p + 20);
         m.uncompressed = le32(cd.data() + p + 24);
         const std::uint16_t nlen = le16(cd.data() + p + 28);
         const std::uint16_t elen = le16(cd.data() + p + 30);
         const std::uint16_t clen = le16(cd.data() + p + 32);
         m.local_offset = le32(cd.data() + p + 42);
         if (p + 46 + nlen > cd.size()) break;
         m.name.assign(reinterpret_cast<const char*>(cd.data() + p + 46), nlen);
         const std::uint8_t* extra = cd.data() + p + 46 + nlen;
         std::size_t ep = 0;
         while (ep + 4 <= elen) {
            const std::uint16_t id = le16(extra + ep);
            const std::uint16_t len = le16(extra + ep + 2);
            if (ep + 4 + len > elen) break;
            if (id == 0x0001) {
               std::size_t q = ep + 4;
               if (m.uncompressed == 0xffffffffu && q + 8 <= ep + 4 + len) {
                  m.uncompressed = le64(extra + q); q += 8;
               }
               if (m.compressed == 0xffffffffu && q + 8 <= ep + 4 + len) {
                  m.compressed = le64(extra + q); q += 8;
               }
               if (m.local_offset == 0xffffffffu && q + 8 <= ep + 4 + len) {
                  m.local_offset = le64(extra + q); q += 8;
               }
            }
            ep += 4 + len;
         }
         _members.push_back(std::move(m));
         p += 46 + nlen + elen + clen;
      }
   }

   FileReader _reader;
   std::vector<ZipMember> _members;
};

bool manifest_matches(const std::filesystem::path& target,
                      const std::filesystem::path& manifest,
                      const nlohmann::json& identity)
{
   std::error_code ec;
   if (!std::filesystem::is_regular_file(target, ec)) return false;
   if (std::filesystem::file_size(target, ec) != identity["size"].get<std::uint64_t>() || ec) return false;
   std::ifstream f(manifest, std::ios::binary);
   if (!f) return false;
   try {
      nlohmann::json got;
      f >> got;
      return got == identity;
   } catch (...) {
      return false;
   }
}

void write_manifest(const std::filesystem::path& manifest, const nlohmann::json& identity)
{
   const auto partial = manifest.string() + ".partial";
   {
      std::ofstream f(partial, std::ios::binary | std::ios::trunc);
      if (!f) throw std::runtime_error("cannot write cache manifest");
      f << identity.dump() << '\n';
   }
   std::error_code ec;
   std::filesystem::rename(partial, manifest, ec);
   if (ec) {
      std::filesystem::remove(manifest, ec);
      std::filesystem::rename(partial, manifest, ec);
   }
}

} // namespace

// ---------------------------------------------------------------- FileReader

FileReader::FileReader(const std::filesystem::path& path) : _path(path)
{
#ifdef _WIN32
   _file = _wfopen(path.c_str(), L"rb");
#else
   _file = std::fopen(path.c_str(), "rb");
#endif
   if (!_file) return;
   std::setvbuf(_file, nullptr, _IOFBF, 4 << 20);
   _ok = true;
   if (seek_file(_file, 0)) {
#ifdef _WIN32
      _fseeki64(_file, 0, SEEK_END);
      _size = static_cast<std::uint64_t>(_ftelli64(_file));
#else
      fseeko(_file, 0, SEEK_END);
      _size = static_cast<std::uint64_t>(ftello(_file));
#endif
      seek_file(_file, 0);
   }
}

std::vector<std::uint8_t> FileReader::pread(std::uint64_t pos, std::size_t size)
{
   if (!_file || !size) return {};
   std::vector<std::uint8_t> out(size);
   if (!seek_file(_file, pos)) return {};
   const std::size_t got = std::fread(out.data(), 1, size, _file);
   out.resize(got);
   return out;
}

RawImage::~RawImage()
{
   if (temporary && !path.empty()) {
      std::error_code ec;
      std::filesystem::remove(path, ec);
   }
}

RawImage::RawImage(RawImage&& other) noexcept : path(std::move(other.path)), temporary(other.temporary)
{
   other.temporary = false;
   other.path.clear();
}

RawImage& RawImage::operator=(RawImage&& other) noexcept
{
   if (this != &other) {
      if (temporary && !path.empty()) {
         std::error_code ec;
         std::filesystem::remove(path, ec);
      }
      path = std::move(other.path);
      temporary = other.temporary;
      other.temporary = false;
      other.path.clear();
   }
   return *this;
}

Result open_raw_image(const std::filesystem::path& input, const RawImageOptions& options,
                      RawImage& image)
{
   std::string lower_path = lower(u8s(input));
   if (lower_path.size() < 4 || lower_path.compare(lower_path.size() - 4, 4, ".zip") != 0) {
      if (!options.raw_cache.empty())
         return Result::failure("--raw-cache is only valid with a zip input");
      if (!options.image_member.empty())
         return Result::failure("--image-member is only valid with a zip input");
      image.path = input;
      image.temporary = false;
      return Result::success();
   }
   try {
      ZipFile zf(input);
      const auto members = zf.disk_image_members();
      std::string member;
      if (!options.image_member.empty()) {
         if (std::find(members.begin(), members.end(), options.image_member) == members.end())
            return Result::failure("requested disk image is not an eligible member of " + u8s(input));
         if (std::count(members.begin(), members.end(), options.image_member) != 1)
            return Result::failure("requested disk image occurs more than once in " + u8s(input));
         member = options.image_member;
      } else if (members.size() == 1) {
         member = members[0];
      } else if (members.empty()) {
         return Result::failure(u8s(input) + " contains no .raw or .iso disk image");
      } else {
         return Result::failure(u8s(input) + " contains multiple disk images; select one with --image-member");
      }
      const ZipMember* info = zf.find(member);
      if (!info) return Result::failure("selected zip member was not found");
      nlohmann::json identity{{"schema", 1}, {"member", member},
                              {"size", info->uncompressed},
                              {"crc32", [&] {
                                 char buf[16];
                                 std::snprintf(buf, sizeof(buf), "%08x", info->crc);
                                 return std::string(buf);
                              }()}};
      std::filesystem::path target;
      std::filesystem::path manifest;
      if (!options.raw_cache.empty()) {
         target = std::filesystem::absolute(options.raw_cache);
         manifest = target.string() + ".spike-extract.json";
         if (!target.parent_path().empty())
            std::filesystem::create_directories(target.parent_path());
      } else {
         const auto dir = options.temp_dir.empty() ? std::filesystem::temp_directory_path() : options.temp_dir;
         std::filesystem::create_directories(dir);
         const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
         target = dir / ("spike-extract-" + std::to_string(stamp) + ".raw");
         image.temporary = true;
      }
      if (!manifest.empty() && manifest_matches(target, manifest, identity)) {
         if (options.log) options.log("reusing decompressed image: " + u8s(target));
         if (options.progress) options.progress("Opening SPIKE 3 card: reusing decompressed image", 1.0);
         image.path = target;
         return Result::success();
      }
      const auto partial = target.string() + ".partial";
      try {
         if (options.log)
            options.log("decompressing " + member + " -> " + u8s(partial) + " (" +
                        std::to_string(double(info->uncompressed) / 1e9) + " GB, one-time)");
         auto report = [&](std::uint64_t done, std::uint64_t total) {
            if (!options.progress) return;
            options.progress("Opening SPIKE 3 card: unpacking its image (" +
                             std::to_string(double(done) / 1e9) + " / " +
                             std::to_string(double(total) / 1e9) + " GB)",
                             total ? double(done) / double(total) : -1.0);
         };
         zf.decompress(*info, partial, report);
         std::error_code ec;
         std::filesystem::remove(manifest, ec);
         std::filesystem::rename(partial, target, ec);
         if (ec) {
            std::filesystem::remove(target, ec);
            std::filesystem::rename(partial, target, ec);
            if (ec) throw std::runtime_error("cannot move decompressed image into place");
         }
         if (!manifest.empty()) write_manifest(manifest, identity);
         image.path = target;
         return Result::success();
      } catch (...) {
         std::error_code ec;
         std::filesystem::remove(partial, ec);
         if (image.temporary) std::filesystem::remove(target, ec);
         throw;
      }
   } catch (const std::exception& e) {
      return Result::failure(e.what());
   }
}

// ---------------------------------------------------------------- partitions

std::vector<Partition> partitions(const std::filesystem::path& image)
{
   FileReader file(image);
   if (!file.ok()) throw std::runtime_error("cannot open image: " + u8s(image));
   auto table = [&](std::uint64_t lba) {
      std::vector<std::tuple<std::uint8_t, std::uint64_t, std::uint64_t>> out;
      const auto mbr = file.pread(lba * 512, 512);
      if (mbr.size() < 512) return out;
      for (int i = 0; i < 4; ++i) {
         const std::uint8_t* e = mbr.data() + 446 + 16 * i;
         if (!e[4]) continue;
         out.emplace_back(e[4], le32(e + 8), le32(e + 12));
      }
      return out;
   };
   std::vector<Partition> result;
   std::uint64_t extended = 0;
   bool has_extended = false;
   int number = 1;
   for (const auto& [type, start, count] : table(0)) {
      result.push_back({number++, type, start, count});
      if (type == 0x05 || type == 0x0f || type == 0x85) {
         extended = start;
         has_extended = true;
      }
   }
   if (has_extended) {
      std::uint64_t current = 0;
      int num = 5;
      for (;;) {
         std::uint64_t next = 0;
         bool found_next = false;
         bool any = false;
         for (const auto& [type, start, count] : table(extended + current)) {
            any = true;
            if (type == 0x05 || type == 0x0f || type == 0x85) {
               next = start;
               found_next = true;
            } else {
               result.push_back({num++, type, extended + current + start, count});
            }
         }
         if (!any || !found_next) break;
         current = next;
      }
   }
   return result;
}

// ---------------------------------------------------------------- ext

Ext::Ext(std::shared_ptr<Reader> reader, std::uint64_t offset)
   : _reader(std::move(reader)), _off(offset)
{
   if (!_reader) throw std::runtime_error("ext has no reader");
   const auto sb = _reader->pread(_off + 1024, 1024);
   if (sb.size() < 1024 || sb[56] != 0x53 || sb[57] != 0xef)
      throw std::runtime_error("not an ext filesystem");
   _bs = 1024u << le32(sb.data() + 24);
   _ipg = le32(sb.data() + 40);
   _isize = le16(sb.data() + 88);
   if (!_isize) _isize = 128;
   _first_block = le32(sb.data() + 20);
   const std::uint32_t incompat = le32(sb.data() + 96);
   _dsize = (incompat & 0x80) ? le16(sb.data() + 254) : 32;
   if (!_dsize) _dsize = 32;
   _label.assign(reinterpret_cast<const char*>(sb.data() + 120),
                 strnlen(reinterpret_cast<const char*>(sb.data() + 120), 16));
   _uuid = hash::hex(std::span<const std::uint8_t>(sb.data() + 104, 16));
   _total = static_cast<std::uint64_t>(le32(sb.data() + 4)) * _bs;
}

std::vector<std::uint8_t> Ext::pread(std::uint64_t pos, std::size_t n) const
{
   auto v = _reader->pread(_off + pos, n);
   if (v.size() < n) throw std::runtime_error("ext read past end of image");
   return v;
}

std::vector<std::uint8_t> Ext::block(std::uint64_t n, std::uint64_t count) const
{
   return pread(n * _bs, static_cast<std::size_t>(_bs * count));
}

std::vector<std::uint8_t> Ext::inode(std::uint32_t ino) const
{
   const std::uint64_t g = (ino - 1) / _ipg;
   const std::uint64_t idx = (ino - 1) % _ipg;
   const auto gd = _reader->pread(_off + static_cast<std::uint64_t>(_first_block + 1) * _bs +
                                     g * _dsize, _dsize);
   if (gd.size() < 12) throw std::runtime_error("ext group descriptor is truncated");
   std::uint64_t itab = le32(gd.data() + 8);
   if (_dsize >= 44) itab |= static_cast<std::uint64_t>(le32(gd.data() + 40)) << 32;
   return pread(itab * _bs + idx * _isize, _isize);
}

bool Ext::extents(const std::vector<std::uint8_t>& node, std::vector<Extent>& out) const
{
   if (node.size() < 12) return false;
   const std::uint16_t magic = le16(node.data());
   if (magic != 0xf30a) return false;
   const std::uint16_t entries = le16(node.data() + 2);
   const std::uint16_t depth = le16(node.data() + 6);
   for (std::uint16_t k = 0; k < entries; ++k) {
      if (12 + 12ull * k + 12 > node.size()) break;
      const std::uint8_t* e = node.data() + 12 + 12 * k;
      if (depth == 0) {
         const std::uint32_t lo = le32(e);
         const std::uint16_t len = le16(e + 4);
         const std::uint16_t hi = le16(e + 6);
         const std::uint32_t plo = le32(e + 8);
         const bool init = len <= 32768;
         out.push_back({lo, (std::uint64_t(hi) << 32) | plo,
                        std::uint64_t(init ? len : len - 32768), init});
      } else {
         const std::uint32_t plo = le32(e + 4);
         const std::uint16_t phi = le16(e + 8);
         extents(block((std::uint64_t(phi) << 32) | plo), out);
      }
   }
   return true;
}

std::vector<Extent> Ext::blocklist(std::uint32_t ino, const std::vector<std::uint8_t>& node) const
{
   std::vector<Extent> out;
   if (node.size() < 112) throw std::runtime_error("ext inode is truncated");
   if (le32(node.data() + 32) & 0x80000u) {
      std::vector<std::uint8_t> root(node.begin() + 40, node.begin() + 100);
      extents(root, out);
   } else {
      std::vector<std::uint32_t> blocks;
      for (int i = 0; i < 12; ++i) blocks.push_back(le32(node.data() + 40 + 4 * i));
      auto ind = [&](auto&& self, std::uint32_t b, int lvl) -> void {
         if (!b) return;
         const auto raw = block(b);
         for (std::uint32_t i = 0; i < _bs / 4; ++i) {
            const std::uint32_t v = le32(raw.data() + 4 * i);
            if (lvl == 1) blocks.push_back(v);
            else self(self, v, lvl - 1);
         }
      };
      ind(ind, le32(node.data() + 40 + 48), 1);
      ind(ind, le32(node.data() + 40 + 52), 2);
      ind(ind, le32(node.data() + 40 + 56), 3);
      for (std::uint64_t i = 0; i < blocks.size(); ++i)
         if (blocks[i]) out.push_back({i, blocks[i], 1, true});
   }
   std::sort(out.begin(), out.end(), [](const Extent& a, const Extent& b) { return a.logical_block < b.logical_block; });
   return out;
}

std::pair<std::uint16_t, std::uint64_t> Ext::stat(std::uint32_t ino)
{
   const auto node = inode(ino);
   if (node.size() < 112) throw std::runtime_error("ext inode is truncated");
   const std::uint16_t mode = le16(node.data());
   const std::uint64_t size = static_cast<std::uint64_t>(le32(node.data() + 4)) |
      (static_cast<std::uint64_t>(le32(node.data() + 108)) << 32);
   return {mode, size};
}

std::string Ext::readlink(std::uint32_t ino)
{
   const auto node = inode(ino);
   const auto [mode, size] = stat(ino);
   (void)mode;
   if (size < 60)
      return std::string(reinterpret_cast<const char*>(node.data() + 40), static_cast<std::size_t>(size));
   const auto data = read(ino);
   return std::string(data.begin(), data.end());
}

void Ext::stream_extent(std::uint64_t pblock, std::uint64_t count, std::uint64_t limit,
                        const std::function<void(std::uint64_t, const std::uint8_t*, std::size_t)>& emit) const
{
   const std::uint64_t span = std::min<std::uint64_t>(count * _bs, limit);
   std::uint64_t pos = 0;
   const std::uint64_t chunk = 8ull << 20;
   while (pos < span) {
      const std::size_t n = static_cast<std::size_t>(std::min<std::uint64_t>(chunk, span - pos));
      const auto data = pread(pblock * _bs + pos, n);
      emit(pos, data.data(), data.size());
      pos += n;
   }
}

std::vector<std::uint8_t> Ext::read(std::uint32_t ino)
{
   const auto node = inode(ino);
   const auto [mode, size] = stat(ino);
   (void)mode;
   std::vector<std::uint8_t> out(static_cast<std::size_t>(size), 0);
   for (const auto& e : blocklist(ino, node)) {
      const std::uint64_t pos = e.logical_block * _bs;
      if (pos >= size || !e.initialized) continue;
      stream_extent(e.physical_block, e.blocks, size - pos,
                    [&](std::uint64_t off, const std::uint8_t* p, std::size_t n) {
                       std::memcpy(out.data() + pos + off, p, n);
                    });
   }
   return out;
}

void Ext::read_to(std::uint32_t ino, std::FILE* out)
{
   const auto node = inode(ino);
   const auto [mode, size] = stat(ino);
   (void)mode;
   std::uint64_t written = 0;
   auto zeros = [&](std::uint64_t n) {
      std::vector<std::uint8_t> z(static_cast<std::size_t>(std::min<std::uint64_t>(n, 1 << 20)), 0);
      while (n) {
         const std::size_t take = static_cast<std::size_t>(std::min<std::uint64_t>(n, z.size()));
         if (std::fwrite(z.data(), 1, take, out) != take)
            throw std::runtime_error("cannot write extracted file");
         n -= take;
      }
   };
   for (const auto& e : blocklist(ino, node)) {
      const std::uint64_t pos = e.logical_block * _bs;
      if (pos >= size) continue;
      if (pos > written) { zeros(pos - written); written = pos; }
      if (!e.initialized) {
         const std::uint64_t n = std::min<std::uint64_t>(e.blocks * _bs, size - pos);
         zeros(n);
         written += n;
         continue;
      }
      stream_extent(e.physical_block, e.blocks, size - pos,
                    [&](std::uint64_t, const std::uint8_t* p, std::size_t n) {
                       if (std::fwrite(p, 1, n, out) != n)
                          throw std::runtime_error("cannot write extracted file");
                       written += n;
                    });
   }
   if (written < size) zeros(size - written);
}

void Ext::stream(std::uint32_t ino, const std::function<void(const std::uint8_t*, std::size_t)>& emit)
{
   const auto node = inode(ino);
   const auto [mode, size] = stat(ino);
   (void)mode;
   std::uint64_t written = 0;
   auto zeros = [&](std::uint64_t n) {
      std::vector<std::uint8_t> z(static_cast<std::size_t>(std::min<std::uint64_t>(n, 1 << 20)), 0);
      while (n) {
         const std::size_t take = static_cast<std::size_t>(std::min<std::uint64_t>(n, z.size()));
         emit(z.data(), take);
         n -= take;
      }
   };
   for (const auto& e : blocklist(ino, node)) {
      const std::uint64_t pos = e.logical_block * _bs;
      if (pos >= size) continue;
      if (pos > written) { zeros(pos - written); written = pos; }
      if (!e.initialized) {
         const std::uint64_t n = std::min<std::uint64_t>(e.blocks * _bs, size - pos);
         zeros(n);
         written += n;
         continue;
      }
      stream_extent(e.physical_block, e.blocks, size - pos,
                    [&](std::uint64_t, const std::uint8_t* p, std::size_t n) {
                       emit(p, n);
                       written += n;
                    });
   }
   if (written < size) zeros(size - written);
}

void Ext::read_to(std::uint32_t ino, const std::filesystem::path& path)
{
   if (!path.parent_path().empty()) std::filesystem::create_directories(path.parent_path());
#ifdef _WIN32
   std::FILE* f = _wfopen(path.c_str(), L"wb");
#else
   std::FILE* f = std::fopen(path.c_str(), "wb");
#endif
   if (!f) throw std::runtime_error("cannot write " + u8s(path));
   try {
      read_to(ino, f);
   } catch (...) {
      std::fclose(f);
      throw;
   }
   if (std::fclose(f) != 0)
      throw std::runtime_error("closing " + u8s(path) + " failed");
}

std::string Ext::md5(std::uint32_t ino)
{
   const auto node = inode(ino);
   const auto [mode, size] = stat(ino);
   (void)mode;
   hash::Md5 h;
   std::uint64_t written = 0;
   auto zeros = [&](std::uint64_t n) {
      std::vector<std::uint8_t> z(static_cast<std::size_t>(std::min<std::uint64_t>(n, 1 << 20)), 0);
      while (n) {
         const std::size_t take = static_cast<std::size_t>(std::min<std::uint64_t>(n, z.size()));
         h.update(z.data(), take);
         n -= take;
      }
   };
   for (const auto& e : blocklist(ino, node)) {
      const std::uint64_t pos = e.logical_block * _bs;
      if (pos >= size) continue;
      if (pos > written) { zeros(pos - written); written = pos; }
      if (!e.initialized) {
         const std::uint64_t n = std::min<std::uint64_t>(e.blocks * _bs, size - pos);
         zeros(n);
         written += n;
         continue;
      }
      stream_extent(e.physical_block, e.blocks, size - pos,
                    [&](std::uint64_t, const std::uint8_t* p, std::size_t n) {
                       h.update(p, n);
                       written += n;
                    });
   }
   if (written < size) zeros(size - written);
   return h.hex_finish();
}

std::vector<std::uint8_t> Ext::read_head(std::uint32_t ino, std::size_t n)
{
   const auto node = inode(ino);
   const auto [mode, size] = stat(ino);
   (void)mode;
   n = static_cast<std::size_t>(std::min<std::uint64_t>(n, size));
   std::vector<std::uint8_t> out(n, 0);
   for (const auto& e : blocklist(ino, node)) {
      const std::uint64_t pos = e.logical_block * _bs;
      if (pos >= n || !e.initialized) continue;
      stream_extent(e.physical_block, e.blocks, n - pos,
                    [&](std::uint64_t off, const std::uint8_t* p, std::size_t m) {
                       std::memcpy(out.data() + pos + off, p, m);
                    });
   }
   return out;
}

std::vector<Ext::DirEntry> Ext::readdir(std::uint32_t ino)
{
   std::vector<DirEntry> out;
   const auto raw = read(ino);
   std::size_t p = 0;
   while (p + 8 <= raw.size()) {
      const std::uint32_t child = le32(raw.data() + p);
      const std::uint16_t reclen = le16(raw.data() + p + 4);
      const std::uint8_t namelen = raw[p + 6];
      const std::uint8_t ftype = raw[p + 7];
      if (reclen < 8) break;
      if (p + 8 + namelen > raw.size()) break;
      const std::string name(reinterpret_cast<const char*>(raw.data() + p + 8), namelen);
      if (child && name != "." && name != "..")
         out.push_back({name, child, ftype});
      p += reclen;
   }
   std::sort(out.begin(), out.end(), [](const DirEntry& a, const DirEntry& b) { return a.name < b.name; });
   return out;
}

std::uint32_t Ext::resolve(const std::string& path)
{
   std::uint32_t ino = 2;
   std::size_t start = 0;
   while (start < path.size()) {
      while (start < path.size() && path[start] == '/') ++start;
      if (start >= path.size()) break;
      const auto end = path.find('/', start);
      const std::string part = path.substr(start, end == std::string::npos ? std::string::npos : end - start);
      bool found = false;
      for (const auto& e : readdir(ino)) {
         if (e.name == part) {
            ino = e.inode;
            found = true;
            break;
         }
      }
      if (!found) throw std::runtime_error("not found: " + path);
      if (end == std::string::npos) break;
      start = end + 1;
   }
   return ino;
}

// ---------------------------------------------------------------- FAT

Fat::Fat(const std::filesystem::path& image, std::uint64_t offset) : _off(offset)
{
   _reader = std::make_unique<FileReader>(image);
   if (!_reader->ok()) throw std::runtime_error("cannot open FAT image");
   const auto b = _reader->pread(offset, 512);
   if (b.size() < 512) throw std::runtime_error("FAT boot sector is truncated");
   _bps = le16(b.data() + 11);
   _spc = b[13];
   _res = le16(b.data() + 14);
   _nfat = b[16];
   _rootent = le16(b.data() + 17);
   const std::uint32_t total = le16(b.data() + 19) ? le16(b.data() + 19) : le32(b.data() + 32);
   _spf = le16(b.data() + 22) ? le16(b.data() + 22) : le32(b.data() + 36);
   _rootdir_sectors = (static_cast<std::uint32_t>(_rootent) * 32 + _bps - 1) / _bps;
   _data_start = _res + _nfat * _spf + _rootdir_sectors;
   const std::uint32_t clusters = (total - _data_start) / _spc;
   _bits = clusters < 4085 ? 12 : (clusters < 65525 ? 16 : 32);
   _root_cluster = _bits == 32 ? le32(b.data() + 44) : 0;
   _fat = _reader->pread(_off + _res * _bps, static_cast<std::size_t>(_spf) * _bps);
}

std::uint32_t Fat::next_cluster(std::uint32_t c) const
{
   if (_bits == 12) {
      const auto i = c + c / 2;
      if (i + 2 > _fat.size()) return 0xffffffffu;
      std::uint32_t v = le16(_fat.data() + i);
      v = (c & 1) ? (v >> 4) : (v & 0xfff);
      return v >= 0xff8 ? 0xffffffffu : v;
   }
   if (_bits == 16) {
      if (c * 2 + 2 > _fat.size()) return 0xffffffffu;
      const std::uint32_t v = le16(_fat.data() + c * 2);
      return v >= 0xfff8 ? 0xffffffffu : v;
   }
   if (c * 4 + 4 > _fat.size()) return 0xffffffffu;
   const std::uint32_t v = le32(_fat.data() + c * 4) & 0x0fffffffu;
   return v >= 0x0ffffff8u ? 0xffffffffu : v;
}

std::vector<std::uint32_t> Fat::chain(std::uint32_t c) const
{
   std::vector<std::uint32_t> out;
   while (c && c >= 2 && out.size() < 10000000) {
      out.push_back(c);
      c = next_cluster(c);
   }
   return out;
}

std::vector<std::uint8_t> Fat::read_cluster(std::uint32_t c) const
{
   const std::uint64_t lba = _data_start + static_cast<std::uint64_t>(c - 2) * _spc;
   return _reader->pread(_off + lba * _bps, static_cast<std::size_t>(_spc) * _bps);
}

std::vector<std::uint8_t> Fat::dir_data(std::uint32_t cluster) const
{
   if (cluster == 0 && _bits != 32) {
      const std::uint64_t lba = _res + static_cast<std::uint64_t>(_nfat) * _spf;
      return _reader->pread(_off + lba * _bps, static_cast<std::size_t>(_rootdir_sectors) * _bps);
   }
   std::vector<std::uint8_t> out;
   for (auto c : chain(cluster)) {
      const auto d = read_cluster(c);
      out.insert(out.end(), d.begin(), d.end());
   }
   return out;
}

std::vector<Fat::DirEntry> Fat::readdir()
{
   const auto raw = dir_data(_root_cluster);
   std::vector<DirEntry> out;
   std::vector<std::uint16_t> lfn;
   auto utf8 = [](const std::vector<std::uint16_t>& units) {
      std::string text;
      for (std::size_t i = 0; i < units.size(); ++i) {
         const std::uint32_t cp = units[i];
         if (!cp || cp == 0xffff) break;
         if (cp < 0x80) text.push_back(char(cp));
         else if (cp < 0x800) {
            text.push_back(char(0xc0 | (cp >> 6)));
            text.push_back(char(0x80 | (cp & 0x3f)));
         } else {
            text.push_back(char(0xe0 | (cp >> 12)));
            text.push_back(char(0x80 | ((cp >> 6) & 0x3f)));
            text.push_back(char(0x80 | (cp & 0x3f)));
         }
      }
      return text;
   };
   for (std::size_t i = 0; i + 32 <= raw.size(); i += 32) {
      const std::uint8_t* e = raw.data() + i;
      if (e[0] == 0) break;
      if (e[0] == 0xe5) { lfn.clear(); continue; }
      if (e[11] == 0x0f) {
         std::vector<std::uint16_t> part;
         for (int o : {1, 3, 5, 7, 9, 14, 16, 18, 20, 22, 24, 28, 30})
            part.push_back(le16(e + o));
         lfn.insert(lfn.begin(), part.begin(), part.end());
         continue;
      }
      std::string name;
      if (!lfn.empty()) {
         name = utf8(lfn);
      } else {
         name.assign(reinterpret_cast<const char*>(e), 8);
         while (!name.empty() && name.back() == ' ') name.pop_back();
         std::string ext(reinterpret_cast<const char*>(e + 8), 3);
         while (!ext.empty() && ext.back() == ' ') ext.pop_back();
         if (!ext.empty()) name += "." + ext;
      }
      lfn.clear();
      if (name == "." || name == ".." || (e[11] & 0x08)) continue;
      const std::uint32_t first = (static_cast<std::uint32_t>(le16(e + 20)) << 16) | le16(e + 26);
      const std::uint32_t size = le32(e + 28);
      out.push_back({name, first, size, bool(e[11] & 0x10)});
   }
   std::sort(out.begin(), out.end(), [](const DirEntry& a, const DirEntry& b) { return a.name < b.name; });
   return out;
}

void Fat::read_to(std::uint32_t cluster, std::uint64_t size, std::FILE* out)
{
   std::uint64_t got = 0;
   for (auto c : chain(cluster)) {
      const auto d = read_cluster(c);
      const std::size_t take = static_cast<std::size_t>(std::min<std::uint64_t>(d.size(), size - got));
      if (take && std::fwrite(d.data(), 1, take, out) != take)
         throw std::runtime_error("cannot write extracted file");
      got += take;
      if (got >= size) break;
   }
   if (got != size) throw std::runtime_error("FAT cluster chain ended before declared size");
}

// ---------------------------------------------------------------- SIDX

bool parse_sidx(const std::vector<std::uint8_t>& data, SidxHeader& header,
                std::vector<SidxRecord>& records, std::string& error, std::size_t base)
{
   records.clear();
   try {
      if (base + 8 > data.size() || std::memcmp(data.data() + base, "SIDX", 4) != 0) {
         error = "not a SIDX index";
         return false;
      }
      std::size_t p = base + 4;
      std::uint64_t length = le32(data.data() + p);
      p += 4;
      if (length == 0xffffffffu) {
         if (p + 8 > data.size()) throw std::runtime_error("SIDX length is truncated");
         length = le64(data.data() + p);
         p += 8;
      }
      const std::size_t sdat = static_cast<std::size_t>(p + length + 8);
      if (p + 32 + 8 + 4 > data.size()) throw std::runtime_error("SIDX header is truncated");
      const std::string raw_name(reinterpret_cast<const char*>(data.data() + p), 28);
      header.name = raw_name.substr(0, raw_name.find('\0'));
      header.code.assign(reinterpret_cast<const char*>(data.data() + p + 28), 4);
      p += 32;
      const std::uint8_t major = data[p], minor = data[p + 1], patch = data[p + 2], ptype = data[p + 3];
      p += 4 + 4;
      header.count = le32(data.data() + p);
      p += 8;
      header.version = std::to_string(major) + "." + std::to_string(minor) + "." + std::to_string(patch);
      switch (ptype) {
      case 1: header.pkg_type = "SPIKE1"; break;
      case 2: header.pkg_type = "GAME"; break;
      case 3: header.pkg_type = "SPIKE2"; break;
      default: header.pkg_type = "UNKNOWN(" + std::to_string(ptype) + ")"; break;
      }
      header.total_size = 0;
      header.sdat_offset = sdat;
      std::vector<std::uint8_t> strs;
      while (p + 8 <= data.size()) {
         const std::string tag(reinterpret_cast<const char*>(data.data() + p), 4);
         const std::uint32_t ln = le32(data.data() + p + 4);
         const std::size_t body_at = p + 8;
         if (body_at + ln > data.size()) break;
         const std::uint8_t* body = data.data() + body_at;
         if (tag == "SZ64") {
            if (ln >= 8) header.total_size = le64(body);
         } else if (tag == "STRS") {
            strs.assign(body, body + ln);
         } else if (tag == "FI64" || tag == "FINF") {
            const bool wide = tag == "FI64";
            if ((wide && ln < 25 + 41) || (!wide && ln < 9 + 41)) throw std::runtime_error("SIDX record is truncated");
            std::uint64_t no = wide ? le64(body) : le32(body);
            std::uint64_t size = wide ? le64(body + 8) : le32(body + 4);
            std::uint64_t off = wide ? le64(body + 16) : le32(body + 8);
            const std::uint16_t q = wide ? 32 : 16;
            const std::uint16_t perm = le16(body + q);
            const std::uint16_t uid = le16(body + q + 2);
            if (no >= strs.size()) throw std::runtime_error("SIDX string offset is out of range");
            const auto end = std::find(strs.begin() + static_cast<std::ptrdiff_t>(no), strs.end(), 0);
            SidxRecord rec;
            rec.path.assign(reinterpret_cast<const char*>(strs.data() + no),
                            static_cast<std::size_t>(end - (strs.begin() + static_cast<std::ptrdiff_t>(no))));
            rec.size = size;
            rec.offset = off;
            rec.perm = perm;
            rec.uid = uid;
            rec.hmac_sha1 = hash::hex(std::span<const std::uint8_t>(body + q + 5, 20));
            rec.md5 = hash::hex(std::span<const std::uint8_t>(body + q + 25, 16));
            records.push_back(std::move(rec));
         } else if (tag == "FEND") {
            break;
         }
         p = body_at + ln;
      }
      return true;
   } catch (const std::exception& e) {
      error = e.what();
      return false;
   }
}

// ---------------------------------------------------------------- partition helpers

bool is_luks2(Reader& reader, std::uint64_t offset)
{
   const auto h = reader.pread(offset, 8);
   return h.size() >= 8 && std::memcmp(h.data(), "LUKS\xba\xbe", 6) == 0 && h[6] == 0 && h[7] == 2;
}

std::unique_ptr<Ext> open_partition_ext(const std::filesystem::path& image,
                                        std::uint64_t start_lba,
                                        const std::vector<std::uint8_t>* key)
{
   try {
      auto base = std::make_shared<FileReader>(image);
      if (!base->ok()) return nullptr;
      const std::uint64_t off = start_lba * 512;
      if (is_luks2(*base, off)) {
         if (!key) return nullptr;
         crypto::Luks2Unlock unlocked;
         if (!crypto::luks2_unlock(*base, off, *key, unlocked)) return nullptr;
         auto luks = std::make_shared<crypto::Luks2Reader>(
            base, unlocked.segment_offset, std::move(unlocked.master_key), unlocked.sector_size);
         return std::make_unique<Ext>(luks, 0);
      }
      return std::make_unique<Ext>(base, off);
   } catch (...) {
      return nullptr;
   }
}

bool find_game_dir(Ext& ext, std::string& name)
{
   try {
      for (const auto& e : ext.readdir(2)) {
         if (e.type != 2 || e.name == "lost+found" || e.name == "spk") continue;
         try {
            for (const auto& child : ext.readdir(e.inode)) {
               if (child.name == "game" && child.type == 1) {
                  name = e.name;
                  return true;
               }
            }
         } catch (...) {
         }
      }
   } catch (...) {
   }
   return false;
}

std::string game_dir(Ext& ext)
{
   std::string name;
   if (!find_game_dir(ext, name)) throw std::runtime_error("no game directory found");
   return name;
}

bool partition_has_path(Ext& ext, const std::string& path)
{
   try {
      ext.resolve(path);
      return true;
   } catch (...) {
      return false;
   }
}

std::string platform(const std::filesystem::path& image)
{
   auto parts = partitions(image);
   auto base = std::make_shared<FileReader>(image);
   for (const auto& p : parts) {
      if (p.type == 0x83 && base->ok() && is_luks2(*base, p.offset()))
         return "spike3";
   }
   try {
      auto root = open_partition_ext(image, 0);
      // Find the root partition by /etc/init.d without decrypting.
      for (const auto& p : parts) {
         if (p.type != 0x83) continue;
         auto ext = open_partition_ext(image, p.start_lba);
         if (!ext) continue;
         if (!partition_has_path(*ext, "/etc/init.d")) continue;
         if (partition_has_path(*ext, "/spk/index")) {
            const auto ino = ext->resolve("/spk/index");
            for (const auto& e : ext->readdir(ino)) {
               if (e.type == 1 && e.name.size() >= 5 &&
                   e.name.compare(e.name.size() - 5, 5, ".sidx") == 0) {
                  SidxHeader hdr;
                  std::vector<SidxRecord> recs;
                  std::string err;
                  if (parse_sidx(ext->read(e.inode), hdr, recs, err)) {
                     if (hdr.pkg_type == "SPIKE1") return "spike1";
                     if (hdr.pkg_type == "SPIKE2") return "spike2";
                  }
               }
            }
         }
         break;
      }
   } catch (...) {
   }
   return "spike2";
}

} // namespace spike3::extract::fs
