#include "core/CoreInfo.hpp"
#include "core/CoreLoader.hpp"

#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

using namespace fonetro;

namespace {

int g_failures = 0;

void check(bool condition, const std::string &message)
{
   if (!condition) {
      std::cerr << "FAIL: " << message << '\n';
      ++g_failures;
   }
}

} // namespace

int main(int argc, char **argv)
{
   const std::filesystem::path embed_mrp_core =
       argc > 1 ? argv[1] : std::filesystem::path("F:/projects/embed_mrp/build/libretro/embed_mrp_libretro.dll");

   const std::filesystem::path temp =
       std::filesystem::temp_directory_path() / "fonetro_core_info_test";
   std::error_code ec;
   std::filesystem::remove_all(temp, ec);
   std::filesystem::create_directories(temp, ec);

#ifdef _WIN32
   const std::string ext = ".dll";
#else
   const std::string ext = ".so";
#endif
   const std::filesystem::path alpha = temp / ("alpha_libretro" + ext);
   const std::filesystem::path beta = temp / ("beta_libretro" + ext);
   {
      std::ofstream out(alpha, std::ios::binary);
      out << "placeholder";
   }
   {
      std::ofstream out(beta, std::ios::binary);
      out << "placeholder";
   }
   {
      std::ofstream out(temp / "alpha_libretro.info");
      out << "# RetroArch-compatible core info\n"
          << "display_name = \"Alpha Core\"\n"
          << "authors = Test Author\n"
          << "supported_extensions = mrp|MRP|alpha\n"
          << "license = MIT\n"
          << "corename = alpha\n"
          << "systemname = \"Test System\"\n"
          << "alpha_fps = \"60|50\"  ; core options are NOT stored in .info\n";
   }

   const auto cores = discover_cores({temp});
   check(cores.size() == 2, "discover_cores finds exactly two cores");
   check(cores.size() == 2 && cores[0].id == "alpha", "cores sorted by id");
   check(cores.size() == 2 && cores[0].display_name == "Alpha Core", "display_name parsed");
   check(cores.size() == 2 && cores[0].authors == "Test Author", "authors parsed");
   check(cores.size() == 2 && cores[0].license == "MIT", "license parsed");
   check(cores.size() == 2 && cores[0].corename == "alpha", "corename parsed");
   check(cores.size() == 2 && cores[0].systemname == "Test System", "systemname parsed");
   check(cores.size() == 2 && cores[0].info_path.has_value(), "info_path recorded");
   check(cores.size() == 2 && cores[0].supported_extensions == "mrp|MRP|alpha",
         "supported_extensions parsed");
   check(supports_extension(cores[0], "mrp") && supports_extension(cores[0], ".MRP") &&
             supports_extension(cores[0], "alpha"),
         "extension match is case-insensitive and handles leading dot");
   check(!supports_extension(cores[0], "jar"), "unlisted extension rejected");

   check(cores.size() == 2 && cores[1].id == "beta", "second core id");
   check(cores.size() == 2 && cores[1].display_name == "beta", "no .info fallback display_name");
   check(cores.size() == 2 && !cores[1].info_path.has_value(), "no .info recorded as nullopt");
   check(cores.size() == 2 && cores[1].supported_extensions.empty(),
         "no .info has no supported_extensions");
   check(supports_extension(cores[1], "anything"), "undeclared extensions defer to loaded core");

   // Fallback .info directory (Android: read-only nativeLibraryDir holds only
   // the .so; bundled metadata is copied to <data>/core-info).
   const std::filesystem::path fallback_dir = temp / "core-info";
   std::filesystem::create_directories(fallback_dir, ec);
   {
      std::ofstream out(fallback_dir / "beta_libretro.info");
      out << "display_name = \"Beta Bundled\"\n"
          << "supported_extensions = mrp|jar\n";
   }
   const auto with_fallback = discover_cores({temp}, {fallback_dir});
   check(with_fallback.size() == 2, "fallback discovery keeps core count");
   check(with_fallback.size() == 2 && with_fallback[0].display_name == "Alpha Core",
         "sibling .info takes precedence over fallback dir");
   check(with_fallback.size() == 2 && with_fallback[1].display_name == "Beta Bundled" &&
             with_fallback[1].info_path.has_value() &&
             with_fallback[1].supported_extensions == "mrp|jar",
         "fallback .info directory supplies metadata when sibling is absent");

   check(core_id_from_library("libembed_mrp_libretro.so") == "embed_mrp",
         "Android lib*_libretro.so id extraction");
   check(core_id_from_library("sharpme_libretro.dll") == "sharpme",
         "Windows *_libretro.dll id extraction");

   if (std::filesystem::is_regular_file(embed_mrp_core, ec)) {
      CoreLoader loader(embed_mrp_core);
      std::string error;
      check(loader.load(error), "load real embed_mrp core: " + error);
      struct retro_system_info info{};
      loader.symbols().get_system_info(&info);
      check(info.valid_extensions != nullptr &&
                std::string(info.valid_extensions).find("mrp") != std::string::npos,
            "loaded core valid_extensions covers mrp");
      check(info.need_fullpath && info.block_extract, "loaded core path flags");
      loader.unload();
   }

   if (g_failures == 0) {
      std::cout << "PASS: .info parsing, core discovery and valid_extensions fallback\n";
   }
   return g_failures == 0 ? 0 : 1;
}
