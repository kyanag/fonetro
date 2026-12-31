#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace fonetro {

// Metadata from a RetroArch-compatible <id>_libretro.info file (§4.1).
// Core options are deliberately NOT part of .info: they are registered at
// runtime by the core via SET_VARIABLES / SET_CORE_OPTIONS*.
struct CoreInfo {
   std::filesystem::path library_path;
   std::optional<std::filesystem::path> info_path;
   std::string id;
   std::string display_name;
   std::string authors;
   std::string license;
   std::string corename;
   std::string systemname;
   std::string supported_extensions; // '|' separated, lowercase comparison
};

CoreInfo parse_info_file(const CoreInfo &base, const std::filesystem::path &info_path);
// info_directories is an optional fallback search path for `<core-stem>.info`
// when no .info sits next to the core library (Android: read-only
// nativeLibraryDir cannot hold metadata, so bundled .info files live in the
// writable data dir instead).
std::vector<CoreInfo> discover_cores(const std::vector<std::filesystem::path> &directories,
                                     const std::vector<std::filesystem::path> &info_directories = {});
std::string core_id_from_library(const std::filesystem::path &library_path);
// Returns true if ext (with or without leading '.') appears in supported_extensions.
// An empty supported_extensions means "not declared" -> defer to the loaded core's
// retro_get_system_info().valid_extensions.
bool supports_extension(const CoreInfo &info, const std::string &extension);

} // namespace fonetro
