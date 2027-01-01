#include "spike_extract.hpp"

#include "spike_extract_filesystem.hpp"
#include "spike_extract_image.hpp"
#include "spike_extract_import.hpp"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

namespace spike3::extract {

namespace {

using Options = std::vector<std::string>;

void print_usage(std::ostream& out)
{
   out << "spk_extract " << kVersion << " (native Spike 2/3 card extractor)\n\n"
       << "Usage:\n"
       << "  spk_extract --help | --version\n"
       << "  spk_extract IMAGE extractall DEST [--kiki] [--key FILE] [--raw-cache FILE] [--image-member NAME]\n"
       << "  spk_extract IMAGE parts\n"
       << "  spk_extract IMAGE ls|tree PART [/path] [--key FILE]\n"
       << "  spk_extract IMAGE cat PART /path [--key FILE]\n"
       << "  spk_extract IMAGE dump PART [/path] DEST [--key FILE]\n"
       << "  spk_extract IMAGE sidx|verify [FILE|LIMIT]\n"
       << "  spk_extract IMAGE imgbin [FILE] [--strings]\n"
       << "  spk_extract import-root ROOT [--roms DIR] [--link]\n"
       << "  spk_extract inspect-root DIR [--json]\n"
       << "  spk_extract inspect-sysroot DIR --platform P --guest-abi ABI [--interpreter PATH] [--json]\n"
       << "  spk_extract inspect-library DIR [--json]\n"
       << "  spk_extract plan-import IMAGE DEST [--raw-cache FILE] [--image-member NAME] [--key FILE] [--json]\n"
       << "  spk_extract relink ROOT --from OLDPATH\n"
       << "  spk_extract PKG.spk spk-list | spk-extract DEST\n";
}

std::string take_option(Options& args, const std::string& name, bool& present, bool& error)
{
   present = false;
   std::string value;
   for (std::size_t i = 0; i < args.size();) {
      if (args[i] == name) {
         if (present) { error = true; return {}; }
         if (i + 1 >= args.size()) { error = true; return {}; }
         value = args[i + 1];
         present = true;
         args.erase(args.begin() + static_cast<std::ptrdiff_t>(i), args.begin() + static_cast<std::ptrdiff_t>(i + 2));
      } else {
         ++i;
      }
   }
   return value;
}

void remove_flag(Options& args, const std::string& name, bool& present)
{
   present = false;
   for (std::size_t i = 0; i < args.size();) {
      if (args[i] == name) {
         present = true;
         args.erase(args.begin() + static_cast<std::ptrdiff_t>(i));
      } else ++i;
   }
}

std::vector<std::uint8_t> load_key(const std::filesystem::path& path)
{
   std::ifstream f(path, std::ios::binary);
   if (!f) throw std::runtime_error("LUKS key not found: " + u8s(path));
   f.seekg(0, std::ios::end);
   const auto size = f.tellg();
   f.seekg(0, std::ios::beg);
   std::vector<std::uint8_t> out(static_cast<std::size_t>(size));
   if (size > 0) f.read(reinterpret_cast<char*>(out.data()), static_cast<std::streamsize>(size));
   return out;
}

int inspect_commands(const Options& original)
{
   Options args = original;
   bool flag = false;
   remove_flag(args, "--json", flag);
   const bool json = flag;

   if (args[0] == "inspect-root" || args[0] == "inspect-library") {
      if (args.size() != 2) {
         std::cerr << "usage: spk_extract " << args[0] << " <dir> [--json]\n";
         return 2;
      }
      if (args[0] == "inspect-root") {
         RootInspection inspection;
         const Result r = image::inspect_kiki_root(args[1], inspection, json);
         if (!r) { std::cerr << r.message << '\n'; return 1; }
         return inspection.complete ? 0 : 2;
      }
      const Result r = image::inspect_kiki_library(args[1], json);
      if (!r) { std::cerr << r.message << '\n'; return 1; }
      return 0;
   }
   if (args[0] == "inspect-sysroot") {
      bool e = false, p = false, a = false, i = false;
      const auto platform = take_option(args, "--platform", p, e);
      const auto abi = take_option(args, "--guest-abi", a, e);
      const auto interpreter = take_option(args, "--interpreter", i, e);
      if (e || !p || !a || args.size() != 2) {
         std::cerr << "usage: spk_extract inspect-sysroot <dir> --platform PLATFORM --guest-abi ABI [--interpreter PATH] [--json]\n";
         return 2;
      }
      const Result r = image::inspect_kiki_sysroot(args[1], platform, abi, interpreter, json);
      if (!r) { std::cerr << r.message << '\n'; return 1; }
      // Compatibility result is printed; return 0 unless report says incompatible is
      // handled by callers through the JSON field.
      return 0;
   }
   if (args[0] == "import-root") {
      bool e = false, r = false, l = false;
      const auto roms = take_option(args, "--roms", r, e);
      remove_flag(args, "--link", l);
      if (e || args.size() != 2) {
         std::cerr << "usage: spk_extract import-root ROOT [--roms DIR] [--link]\n";
         return 2;
      }
      const Result result = image::import_root(args[1],
         r ? std::filesystem::u8path(roms) : std::filesystem::path(), l);
      if (!result) { std::cerr << result.message << '\n'; return 1; }
      return 0;
   }
   if (args[0] == "plan-import") {
      bool e = false, rc = false, im = false, kp = false;
      const auto raw_cache = take_option(args, "--raw-cache", rc, e);
      const auto member = take_option(args, "--image-member", im, e);
      const auto key = take_option(args, "--key", kp, e);
      if (e || args.size() != 3) {
         std::cerr << "usage: spk_extract plan-import IMAGE DEST [--raw-cache FILE] [--image-member NAME] [--key FILE] [--json]\n";
         return 2;
      }
      const Result r = image::plan_kiki_import(args[1], args[2], raw_cache, member, key, json);
      if (!r) { std::cerr << r.message << '\n'; return 1; }
      return 0;
   }
   if (args[0] == "relink") {
      bool e = false, from = false;
      const auto old_root = take_option(args, "--from", from, e);
      if (e || !from || args.size() != 2) {
         std::cerr << "usage: spk_extract relink <root> --from OLDPATH\n";
         return 2;
      }
      const Result r = image::relink_kiki_root(args[1], old_root, args[1]);
      if (!r) { std::cerr << r.message << '\n'; return 1; }
      return 0;
   }
   return -1;
}

} // namespace

int run_cli(const std::vector<std::string>& original)
{
   if (original.empty() || original[0] == "--help" || original[0] == "-h" || original[0] == "help") {
      print_usage(std::cout);
      return 0;
   }
   if (original[0] == "--version") {
      std::cout << "spk_extract " << kVersion << '\n';
      return 0;
   }
   for (const auto& a : original)
      if (a == "--help" || a == "-h") { print_usage(std::cout); return 0; }

   Options args = original;
   if (args[0] == "inspect-root" || args[0] == "inspect-library" ||
       args[0] == "inspect-sysroot" || args[0] == "plan-import" ||
       args[0] == "relink" || args[0] == "import-root") {
      return inspect_commands(args);
   }
   if (args.size() < 2) { print_usage(std::cerr); return 2; }

   std::string image_input = args[0];
   Options rest(args.begin() + 1, args.end());
   bool error = false, raw_present = false, member_present = false, key_present = false;
   const auto raw_cache = take_option(rest, "--raw-cache", raw_present, error);
   const auto member = take_option(rest, "--image-member", member_present, error);
   const auto key_path = take_option(rest, "--key", key_present, error);
   bool kiki = false;
   remove_flag(rest, "--kiki", kiki);
   bool zip_present = false;
   const auto zip_path = take_option(rest, "--zip", zip_present, error);
   bool json = false;
   remove_flag(rest, "--json", json);
   bool strings = false;
   remove_flag(rest, "--strings", strings);
   if (error || rest.empty()) { print_usage(std::cerr); return 2; }
   const std::string command = rest[0];

   if (command == "spk-list" || command == "spk-extract") {
      if (command == "spk-list") {
         const Result r = image::spk_list(std::filesystem::u8path(image_input));
         if (!r) { std::cerr << r.message << '\n'; return 1; }
      } else {
         if (rest.size() < 2) { std::cerr << "spk-extract needs a destination\n"; return 2; }
         const Result r = image::spk_extract(std::filesystem::u8path(image_input),
                                             std::filesystem::u8path(rest[1]));
         if (!r) { std::cerr << r.message << '\n'; return 1; }
      }
      return 0;
   }

   fs::RawImageOptions ropts;
   if (raw_present) ropts.raw_cache = std::filesystem::u8path(raw_cache);
   ropts.image_member = member;
   fs::RawImage raw;
   const Result opened = fs::open_raw_image(std::filesystem::u8path(image_input), ropts, raw);
   if (!opened) { std::cerr << opened.message << '\n'; return 1; }
   const auto image_path = raw.path;
   const auto key_path_u8 = std::filesystem::u8path(key_path);

   if (command == "parts") {
      const Result r = image::list_partitions(image_path, json);
      if (!r) { std::cerr << r.message << '\n'; return 1; }
      return 0;
   }
   if (command == "extractall") {
      if (rest.size() < 2) { std::cerr << "extractall needs a destination\n"; return 2; }
      ExtractRequest req;
      req.image = image_path;
      req.destination = std::filesystem::u8path(rest[1]);
      req.raw_cache = ropts.raw_cache;
      req.image_member = ropts.image_member;
      if (key_present) req.key_file = key_path_u8;
      std::string plat = "spike2";
      try { plat = fs::platform(image_path); } catch (...) {}
      Result r;
      if (zip_present) req.zip_output = std::filesystem::u8path(zip_path);
      if (kiki) {
         if (plat == "spike3") {
            if (key_present) req.key_file = key_path_u8;
            r = image::extract_kiki_spike3(req);
         } else {
            r = image::extract_kiki_spike2(req);
         }
      } else {
         r = image::extract_partitions(req);
      }
      if (!r) { std::cerr << r.message << '\n'; return 1; }
      return 0;
   }
   if (command == "ls" || command == "tree" || command == "cat" || command == "dump") {
      if (rest.size() < 2) { std::cerr << command << " needs a partition number\n"; return 2; }
      int part = 0;
      try { part = std::stoi(rest[1]); } catch (...) { std::cerr << "invalid partition number\n"; return 2; }
      const std::string guest = rest.size() >= 3 ? rest[2] : "/";
      if (command == "ls" || command == "tree") {
         const Result r = image::list_dir(image_path, part, guest, command == "tree", key_path_u8);
         if (!r) { std::cerr << r.message << '\n'; return 1; }
      } else if (command == "cat") {
         const Result r = image::cat_file(image_path, part, guest, key_path_u8);
         if (!r) { std::cerr << r.message << '\n'; return 1; }
      } else {
         if (rest.size() < 4) { std::cerr << "dump needs PART [/path] DEST\n"; return 2; }
         const std::string gp = rest.size() >= 4 ? rest[2] : "/";
         const auto dest = std::filesystem::u8path(rest.back());
         const Result r = image::dump_partition(image_path, part, gp, dest, key_path_u8);
         if (!r) { std::cerr << r.message << '\n'; return 1; }
      }
      return 0;
   }
   if (command == "sidx" || command == "verify") {
      const bool verify = command == "verify";
      std::string file;
      int limit = 0;
      if (rest.size() >= 2) {
         if (verify) {
            try { limit = std::stoi(rest[1]); } catch (...) { file = rest[1]; }
         } else file = rest[1];
      }
      const Result r = image::sidx_command(image_path, file, verify, limit);
      if (!r) { std::cerr << r.message << '\n'; return 1; }
      return 0;
   }
   if (command == "imgbin") {
      const Result r = image::imgbin_command(image_path, rest.size() >= 2 ? rest[1] : "", strings);
      if (!r) { std::cerr << r.message << '\n'; return 1; }
      return 0;
   }
   std::cerr << "spk_extract: unknown command '" << command << "'\n";
   print_usage(std::cerr);
   return 2;
}

} // namespace spike3::extract

int main(int argc, char** argv)
{
   std::vector<std::string> args;
   args.reserve(argc > 1 ? static_cast<std::size_t>(argc - 1) : 0);
   for (int i = 1; i < argc; ++i) args.emplace_back(argv[i]);
   return spike3::extract::run_cli(args);
}
