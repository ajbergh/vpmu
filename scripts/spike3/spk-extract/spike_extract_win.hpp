// Windows path/link handling for the native extractor.

#pragma once

#include "spike_extract.hpp"

#include <filesystem>
#include <string>

namespace spike3::extract::win {

std::filesystem::path extended_path(const std::filesystem::path& path);
std::string strip_extended_prefix(std::string path);
bool junction_target(const std::filesystem::path& path, std::filesystem::path& target);
bool create_junction(const std::filesystem::path& path, const std::filesystem::path& target);
bool remove_link_path(const std::filesystem::path& path);
Result materialize_links(const std::filesystem::path& output, bool partitioned_output);
Result relink_kiki_root(const std::filesystem::path& root,
                        const std::filesystem::path& old_root,
                        const std::filesystem::path& new_root);

} // namespace spike3::extract::win
