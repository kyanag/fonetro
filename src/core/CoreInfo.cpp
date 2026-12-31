#include "CoreInfo.hpp"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <sstream>

namespace fonetro {

namespace {

std::string trim(const std::string &s)
{
   const auto first = s.find_first_not_of(" \t\r\n");
   if (first == std::string::npos) {
      return {};
   }
   const auto last = s.find_last_not_of(" \t\r\n");
   return s.substr(first, last - first + 1);
}

std::string strip_quotes(std::string s)
{
   s = trim(s);
   if (s.size() >= 2 &&
       ((s.front() == '"' && s.back() == '"') || (s.front() == '\'' && s.back() == '\''))) {
      return s.substr(1, s.size() - 2);
   }
   return s;
}

std::string to_lower(std::string s)
{
   std::transform(s.begin(), s.end(), s.begin(),
                  [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
   return s;
}

} // namespace

std::string core_id_from_library(const std::filesystem::path &library_path)
{
   std::u8string stem8 = library_path.stem().u8string();
   std::string stem(reinterpret_cast<const char *>(stem8.data()), stem8.size());
   const std::string suffix = "_libretro";
   if (stem.size() > suffix.size() &&
       stem.compare(stem.size() - suffix.size(), suffix.size(), suffix) == 0) {
      stem.erase(stem.size() - suffix.size());
   }
   if (stem.compare(0, 3, "lib") == 0 && stem.size() > 3) {
      stem.erase(0, 3);
   }
   return stem;
}

CoreInfo parse_info_file(const CoreInfo &base, const std::filesystem::path &info_path)
{
   CoreInfo result = base;
   std::ifstream file(info_path);
   if (!file) {
      return result;
   }
   result.info_path = info_path;

   std::string line;
   while (std::getline(file, line)) {
      const std::string trimmed = trim(line);
      if (trimmed.empty() || trimmed[0] == '#' || trimmed[0] == ';') {
         continue;
      }
      const auto eq = trimmed.find('=');
      if (eq == std::string::npos) {
         continue;
      }
      const std::string key = to_lower(trim(trimmed.substr(0, eq)));
      const std::string value = strip_quotes(trimmed.substr(eq + 1));
      if (key == "display_name") result.display_name = value;
      else if (key == "authors") result.authors = value;
      else if (key == "license") result.license = value;
      else if (key == "corename") result.corename = value;
      else if (key == "systemname") result.systemname = value;
      else if (key == "supported_extensions") result.supported_extensions = value;
   }
   if (result.display_name.empty()) {
      result.display_name = result.corename.empty() ? result.id : result.corename;
   }
   return result;
}

bool supports_extension(const CoreInfo &info, const std::string &extension)
{
   if (info.supported_extensions.empty()) {
      return true;
   }
   std::string needle = to_lower(trim(extension));
   if (!needle.empty() && needle.front() == '.') {
      needle.erase(needle.begin());
   }
   if (needle.empty()) {
      return false;
   }
   std::stringstream ss(info.supported_extensions);
   std::string token;
   while (std::getline(ss, token, '|')) {
      std::string candidate = to_lower(trim(token));
      if (!candidate.empty() && candidate.front() == '.') {
         candidate.erase(candidate.begin());
      }
      if (candidate == needle) {
         return true;
      }
   }
   return false;
}

std::vector<CoreInfo> discover_cores(const std::vector<std::filesystem::path> &directories,
                                     const std::vector<std::filesystem::path> &info_directories)
{
#ifdef _WIN32
   const std::string pattern = "*_libretro.dll";
#else
   const std::string pattern = "*_libretro.so";
#endif
   std::vector<CoreInfo> result;
   for (const auto &dir : directories) {
      std::error_code ec;
      if (!std::filesystem::is_directory(dir, ec)) {
         continue;
      }
      for (const auto &entry : std::filesystem::directory_iterator(dir, ec)) {
         if (!entry.is_regular_file(ec)) {
            continue;
         }
         std::u8string name8 = entry.path().filename().u8string();
         std::string name(reinterpret_cast<const char *>(name8.data()), name8.size());
         if (name.size() <= pattern.size() - 1 ||
             name.compare(name.size() - (pattern.size() - 1), pattern.size() - 1,
                          pattern.substr(1)) != 0) {
            continue;
         }
         CoreInfo info;
         info.library_path = entry.path();
         info.id = core_id_from_library(entry.path());
         std::filesystem::path info_path = entry.path();
         info_path.replace_extension(".info");
         if (!std::filesystem::is_regular_file(info_path, ec)) {
            info_path.clear();
            std::filesystem::path info_name = entry.path().filename();
            info_name.replace_extension(".info");
            for (const auto &info_dir : info_directories) {
               const std::filesystem::path candidate = info_dir / info_name;
               if (std::filesystem::is_regular_file(candidate, ec)) {
                  info_path = std::move(candidate);
                  break;
               }
            }
         }
         if (!info_path.empty() && std::filesystem::is_regular_file(info_path, ec)) {
            info = parse_info_file(info, info_path);
         } else {
            info.display_name = info.id;
         }
         result.push_back(std::move(info));
      }
   }
   std::sort(result.begin(), result.end(), [](const CoreInfo &a, const CoreInfo &b) {
      return a.id < b.id;
   });
   return result;
}

} // namespace fonetro
