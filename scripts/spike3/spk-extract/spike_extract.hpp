// C++ replacement scaffold for spike_extract.py.
//
// The Python extractor remains the working implementation until each section below is
// ported and verified against it. Keep this API aligned with the Python command names
// (extractall, inspect-root, inspect-library, verify, ...) so the app can switch over
// without changing the builder contract.

#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace spike3::extract {

inline constexpr std::string_view kVersion = "0.2.0";

inline std::string u8s(const std::filesystem::path& path)
{
   const auto text = path.u8string();
   return std::string(text.begin(), text.end());
}

inline std::string u8s_generic(const std::filesystem::path& path)
{
   const auto text = path.generic_u8string();
   return std::string(text.begin(), text.end());
}

enum class Platform {
   unknown,
   spike2,
   spike3,
   spike1,
};

struct Result {
   bool ok = true;
   std::string message;
   std::string game_folder;
   std::string game_sha256;
   bool has_loader = false;

   static Result success() { return {}; }
   static Result failure(std::string error) { return {false, std::move(error)}; }

   explicit operator bool() const { return ok; }
};

struct ExtractRequest {
   std::filesystem::path image;
   std::filesystem::path destination;
   std::filesystem::path raw_cache;
   std::filesystem::path key_file;
   std::vector<std::uint8_t> key_bytes;
   std::string image_member;
   std::function<void(const std::string&)> log;
   std::function<void(const std::string&, double)> progress;
   std::filesystem::path zip_output;
};

struct RootInspection {
   bool complete = false;
   std::string game;
   std::string version;
   std::string layout;
   std::string message;
   std::string json_report;
};

// CLI entry point: `spk_extract IMAGE COMMAND [options...]`.
int run_cli(const std::vector<std::string>& args);

} // namespace spike3::extract
