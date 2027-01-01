#include "spike_extract.hpp"

#include "spike_extract_image.hpp"

#include <iostream>
#include <string>

namespace spike3::extract {

namespace {

void print_usage(std::ostream& out)
{
   out << "spk_extract " << kVersion << "\n"
       << "C++ scaffold for spike_extract.py (Python remains the active extractor).\n\n"
       << "Usage:\n"
       << "  spk_extract --help\n"
       << "  spk_extract --version\n"
       << "  spk_extract IMAGE extractall DEST [--kiki] [--key FILE]\n"
       << "  spk_extract IMAGE parts\n"
       << "  spk_extract IMAGE inspect-library [--json]\n"
       << "  spk_extract IMAGE inspect-root [--json]\n\n"
       << "Commands are scaffolded for the native port and report not-implemented until\n"
       << "the corresponding section is wired to the C++ implementation.\n";
}

int not_implemented(std::string_view command)
{
   std::cerr << "spk_extract: '" << command
             << "' is scaffolded but not implemented in the C++ extractor yet\n";
   return 2;
}

} // namespace

int run_cli(const std::vector<std::string>& args)
{
   if (args.empty() || args[0] == "--help" || args[0] == "-h" || args[0] == "help") {
      print_usage(std::cout);
      return 0;
   }
   if (args[0] == "--version") {
      std::cout << "spk_extract " << kVersion << '\n';
      return 0;
   }

   for (std::size_t i = 0; i < args.size(); ++i) {
      if (args[i] == "--help" || args[i] == "-h") {
         print_usage(std::cout);
         return 0;
      }
   }

   const std::filesystem::path image = args[0];
   if (args.size() < 2) {
      print_usage(std::cerr);
      return 2;
   }
   const std::string& command = args[1];

   if (command == "parts") {
      const Result result = image::list_partitions(image);
      if (!result) {
         std::cerr << result.message << '\n';
         return 1;
      }
      return 0;
   }
   if (command == "inspect-root") {
      RootInspection inspection;
      const Result result = image::inspect_kiki_root(image, inspection);
      if (!result) {
         std::cerr << result.message << '\n';
         return 1;
      }
      return inspection.complete ? 0 : 1;
   }
   if (command == "inspect-library") {
      const Result result = image::inspect_kiki_library(image);
      if (!result) {
         std::cerr << result.message << '\n';
         return 1;
      }
      return 0;
   }
   if (command == "extractall") {
      ExtractRequest request;
      request.image = image;
      if (args.size() < 4) {
         std::cerr << "spk_extract: extractall needs a destination directory\n";
         return 2;
      }
      request.destination = args[2];
      for (std::size_t i = 3; i < args.size(); ++i) {
         if (args[i] == "--key" && i + 1 < args.size()) {
            request.key_file = args[++i];
         }
      }
      const Result result = image::extract_kiki_spike3(request);
      if (!result) {
         std::cerr << result.message << '\n';
         return 1;
      }
      return 0;
   }

   return not_implemented(command);
}

} // namespace spike3::extract

int main(int argc, char** argv)
{
   std::vector<std::string> args;
   args.reserve(argc > 1 ? static_cast<std::size_t>(argc - 1) : 0);
   for (int i = 1; i < argc; ++i) {
      args.emplace_back(argv[i]);
   }
   return spike3::extract::run_cli(args);
}
