// Native readers for card images: file/zip access, MBR, ext2/3/4, FAT, SIDX.

#pragma once

#include "spike_extract.hpp"
#include "spike_extract_reader.hpp"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace spike3::extract::fs {

class FileReader : public Reader {
public:
   explicit FileReader(const std::filesystem::path& path);
   bool ok() const { return _ok; }
   std::vector<std::uint8_t> pread(std::uint64_t pos, std::size_t size) override;
   std::uint64_t size() const { return _size; }
   std::filesystem::path path() const { return _path; }

private:
   std::filesystem::path _path;
   mutable std::FILE* _file = nullptr;
   std::uint64_t _size = 0;
   bool _ok = false;
};

struct Partition {
   int number = 0;
   std::uint8_t type = 0;
   std::uint64_t start_lba = 0;
   std::uint64_t sectors = 0;
   std::uint64_t offset() const { return start_lba * 512; }
};

std::vector<Partition> partitions(const std::filesystem::path& image);

struct Extent {
   std::uint64_t logical_block = 0;
   std::uint64_t physical_block = 0;
   std::uint64_t blocks = 0;
   bool initialized = true;
};

class Ext {
public:
   Ext(std::shared_ptr<Reader> reader, std::uint64_t offset);
   std::shared_ptr<Reader> reader() const { return _reader; }
   std::uint64_t offset() const { return _off; }
   std::uint32_t block_size() const { return _bs; }
   std::string label() const { return _label; }
   std::string uuid() const { return _uuid; }
   std::uint64_t total_size() const { return _total; }

   std::pair<std::uint16_t, std::uint64_t> stat(std::uint32_t ino);
   std::string readlink(std::uint32_t ino);
   std::vector<std::uint8_t> read(std::uint32_t ino);
   void read_to(std::uint32_t ino, std::FILE* out);
   void read_to(std::uint32_t ino, const std::filesystem::path& out);
   void stream(std::uint32_t ino, const std::function<void(const std::uint8_t*, std::size_t)>& emit);
   std::string md5(std::uint32_t ino);
   std::vector<std::uint8_t> read_head(std::uint32_t ino, std::size_t n);
   struct DirEntry {
      std::string name;
      std::uint32_t inode = 0;
      std::uint8_t type = 0;
   };
   std::vector<DirEntry> readdir(std::uint32_t ino);
   std::uint32_t resolve(const std::string& path);

private:
   std::vector<std::uint8_t> pread(std::uint64_t pos, std::size_t n) const;
   std::vector<std::uint8_t> block(std::uint64_t n, std::uint64_t count = 1) const;
   std::vector<std::uint8_t> inode(std::uint32_t ino) const;
   bool extents(const std::vector<std::uint8_t>& node, std::vector<Extent>& out) const;
   std::vector<Extent> blocklist(std::uint32_t ino, const std::vector<std::uint8_t>& node) const;
   void stream_extent(std::uint64_t pblock, std::uint64_t count, std::uint64_t limit,
                      const std::function<void(std::uint64_t, const std::uint8_t*, std::size_t)>& emit) const;

   std::shared_ptr<Reader> _reader;
   std::uint64_t _off = 0;
   std::uint32_t _bs = 0;
   std::uint32_t _ipg = 0;
   std::uint16_t _isize = 128;
   std::uint32_t _first_block = 0;
   std::uint16_t _dsize = 32;
   std::string _label;
   std::string _uuid;
   std::uint64_t _total = 0;
};

class Fat {
public:
   explicit Fat(const std::filesystem::path& image, std::uint64_t offset);
   struct DirEntry {
      std::string name;
      std::uint32_t first_cluster = 0;
      std::uint64_t size = 0;
      bool directory = false;
   };
   std::vector<DirEntry> readdir();
   void read_to(std::uint32_t cluster, std::uint64_t size, std::FILE* out);
   int bits() const { return _bits; }

private:
   std::uint32_t next_cluster(std::uint32_t c) const;
   std::vector<std::uint32_t> chain(std::uint32_t c) const;
   std::vector<std::uint8_t> read_cluster(std::uint32_t c) const;
   std::vector<std::uint8_t> dir_data(std::uint32_t cluster) const;

   std::unique_ptr<FileReader> _reader;
   std::uint64_t _off = 0;
   std::uint16_t _bps = 512;
   std::uint8_t _spc = 0;
   std::uint16_t _res = 0;
   std::uint8_t _nfat = 0;
   std::uint16_t _rootent = 0;
   std::uint32_t _spf = 0;
   std::uint32_t _rootdir_sectors = 0;
   std::uint32_t _data_start = 0;
   std::uint32_t _root_cluster = 0;
   int _bits = 0;
   std::vector<std::uint8_t> _fat;
};

struct SidxRecord {
   std::string path;
   std::uint64_t size = 0;
   std::uint64_t offset = 0;
   std::uint16_t perm = 0;
   std::uint16_t uid = 0;
   std::string hmac_sha1;
   std::string md5;
};

struct SidxHeader {
   std::string name;
   std::string code;
   std::string version;
   std::string pkg_type;
   std::uint32_t count = 0;
   std::uint64_t total_size = 0;
   std::uint64_t sdat_offset = 0;
};

bool parse_sidx(const std::vector<std::uint8_t>& data, SidxHeader& header,
                std::vector<SidxRecord>& records, std::string& error,
                std::size_t base = 0);

struct RawImage {
   std::filesystem::path path;
   bool temporary = false;
   ~RawImage();
   RawImage() = default;
   RawImage(const RawImage&) = delete;
   RawImage& operator=(const RawImage&) = delete;
   RawImage(RawImage&& other) noexcept;
   RawImage& operator=(RawImage&& other) noexcept;
};

struct RawImageOptions {
   std::filesystem::path raw_cache;
   std::string image_member;
   std::filesystem::path temp_dir;
   std::function<void(const std::string&)> log;
   std::function<void(const std::string&, double)> progress;
};

Result open_raw_image(const std::filesystem::path& input, const RawImageOptions& options,
                      RawImage& image);

bool is_luks2(Reader& reader, std::uint64_t offset);
std::unique_ptr<Ext> open_partition_ext(const std::filesystem::path& image,
                                        std::uint64_t start_lba,
                                        const std::vector<std::uint8_t>* key = nullptr);
bool find_game_dir(Ext& ext, std::string& name);
std::string game_dir(Ext& ext);
bool partition_has_path(Ext& ext, const std::string& path);
std::string platform(const std::filesystem::path& image);

} // namespace spike3::extract::fs
