// C++ replacement scaffold for spike_extract.py.
//
// The Python extractor remains the working implementation until each section below is
// ported and verified against it. Keep this API aligned with the Python command names
// (extractall, inspect-root, inspect-library, verify, ...) so the app can switch over
// without changing the builder contract.

#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace spike3::extract {

inline constexpr std::string_view kVersion = "0.1.0-scaffold";

enum class Platform {
   unknown,
   spike2,
   spike3,
   spike1,
};

struct Result {
   bool ok = true;
   std::string message;

   static Result success() { return {}; }
   static Result failure(std::string error) { return {false, std::move(error)}; }

   explicit operator bool() const { return ok; }
};

struct ExtractRequest {
   std::filesystem::path image;
   std::filesystem::path destination;
   std::filesystem::path raw_cache;
   std::filesystem::path key_file;
   std::string image_member;
};

struct RootInspection {
   bool complete = false;
   std::string game;
   std::string version;
   std::string layout;
   std::string message;
};

// CLI entry point: `spk_extract IMAGE COMMAND [options...]`.
int run_cli(const std::vector<std::string>& args);

} // namespace spike3::extract
