// Image, partition, ext4/FAT, and inspection section of the C++ spike_extract replacement.
//
// Planned port of spike_extract.py: raw_image_path, partitions, Ext, Fat, sidx,
// inspect_kiki_root/library, dump_ext/dump_fat, extract_kiki_spike3, and the image
// inspection commands.

#pragma once

#include "spike_extract.hpp"

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace spike3::extract::image {

Platform detect_platform(const std::filesystem::path& image);

Result list_partitions(const std::filesystem::path& image, bool json = false);

Result inspect_kiki_root(const std::filesystem::path& root,
                         RootInspection& inspection,
                         bool json = false);

Result inspect_kiki_library(const std::filesystem::path& root,
                            bool json = false,
                            int max_depth = 2);

Result extract_kiki_spike3(const ExtractRequest& request);

Result extract_kiki_spike2(const ExtractRequest& request);

Result extract_partitions(const ExtractRequest& request);

Result inspect_kiki_sysroot(const std::filesystem::path& root,
                            const std::string& platform,
                            const std::string& guest_abi,
                            const std::string& interpreter,
                            bool json = false);

Result plan_kiki_import(const std::filesystem::path& image,
                        const std::filesystem::path& destination,
                        const std::string& raw_cache,
                        const std::string& image_member,
                        const std::string& key_file,
                        bool json = false);

Result relink_kiki_root(const std::filesystem::path& root,
                        const std::filesystem::path& old_root,
                        const std::filesystem::path& new_root);

Result dump_partition(const std::filesystem::path& image, int part,
                      const std::string& guest_path,
                      const std::filesystem::path& destination,
                      const std::filesystem::path& key_file);

Result list_dir(const std::filesystem::path& image, int part,
                const std::string& guest_path, bool tree,
                const std::filesystem::path& key_file);

Result cat_file(const std::filesystem::path& image, int part,
                const std::string& guest_path,
                const std::filesystem::path& key_file);

Result sidx_command(const std::filesystem::path& image,
                    const std::string& index_file, bool verify, int limit);

Result imgbin_command(const std::filesystem::path& image,
                      const std::string& bin_file, bool strings);

Result spk_list(const std::filesystem::path& package);
Result spk_extract(const std::filesystem::path& package, const std::filesystem::path& destination);

} // namespace spike3::extract::image
