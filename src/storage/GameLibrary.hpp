#pragma once

#include "core/CoreInfo.hpp"
#include "input/VirtualKeypad.hpp"

#include <cstdint>
#include <filesystem>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace fonetro {

// Where a library entry came from. Directory entries are owned by a
// LibrarySource directory and pruned when the file disappears; imported files
// and SAF URIs keep their provenance for future UI (T2.2).
enum class GameSource { Directory, FileImport, SafUri };

const char *to_string(GameSource source);
bool parse_game_source(std::string_view text, GameSource &out);

// A directory to scan or a location that games were imported from.
struct LibrarySource {
   GameSource type = GameSource::Directory;
   std::string location; // UTF-8 directory path or SAF tree URI
};

// One game known to the library. The library layer only describes "what games
// exist"; per-game keypad/core options and saves stay in GameConfig and the
// per-content save directories.
struct GameEntry {
   std::string id;           // stable identity; equals content_hash for files
   std::string content_hash; // FNV-1a 64-bit hex, keys per-game config/save/state
   std::string name;         // display name
   std::string extension;    // lowercase, no leading dot
   std::string path;         // UTF-8 filesystem path (or SAF URI when applicable)
   std::string core_id;      // bound/resolved core; empty = unresolved
   std::string icon;         // optional icon/cover asset key
   GameSource source = GameSource::Directory;
   int64_t added_at = 0;       // Unix seconds
   int64_t last_played_at = 0; // Unix seconds
};

// Persisted library model (data/library.json, format version 1).
struct GameLibraryData {
   int version = 1;
   std::vector<LibrarySource> sources;
   std::vector<GameEntry> games;

   const GameEntry *find_by_id(std::string_view id) const;
   GameEntry *find_by_id(std::string_view id);
   const GameEntry *find_by_content_hash(std::string_view hash) const;
   GameEntry *find_by_content_hash(std::string_view hash);
};

// Per-game settings, stored separately under config/<core_id>/<hash>.cfg.
struct GameConfig {
   std::string keypad_preset = "classic";
   bool keypad_visible = true;
   KeypadMode keypad_mode = KeypadMode::Keyboard;
   std::map<std::string, std::string> core_options;
};

class GameLibrary {
public:
   static constexpr int kFormatVersion = 1;

   static std::string hash_content(const std::filesystem::path &path);

   // --- Lower layer: scan / import produce library entries -----------------
   static std::string extension_of(const std::filesystem::path &path);
   static std::string resolve_core_id(std::string_view extension,
                                      const std::vector<CoreInfo> &cores);
   // Lists regular files under directory sorted by name/path, with content
   // hash, extension, resolved core and source=Directory. Duplicate content is
   // collapsed by id (first path wins).
   static std::vector<GameEntry> scan_directory(const std::filesystem::path &directory,
                                                const std::vector<CoreInfo> &cores);
   // Builds a single entry for a file (import without copying). Returns false
   // with an error if the path is missing or not a regular file.
   static bool import_file(const std::filesystem::path &file,
                           const std::vector<CoreInfo> &cores,
                           GameEntry &out,
                           std::string &error);
   // Refreshes library from one directory source: new files are added,
   // existing entries keep added_at/name/icon/core binding/last_played, and
   // Directory entries under that directory whose files vanished are pruned.
   static void sync_directory(GameLibraryData &library,
                              const LibrarySource &source,
                              const std::vector<CoreInfo> &cores);
   // Adds or replaces an entry by id, preserving added_at/last_played_at when
   // the caller passes zero for an existing entry.
   static void upsert(GameLibraryData &library, GameEntry entry);

   // --- Persistence: versioned JSON with atomic whole-file replace ---------
   static std::string serialize(const GameLibraryData &library);
   static bool deserialize(std::string_view text, GameLibraryData &out,
                           std::string &error);
   static bool load(const std::filesystem::path &path, GameLibraryData &out,
                    std::string &error);
   static bool save(const std::filesystem::path &path,
                    const GameLibraryData &library,
                    std::string &error);

   // --- Per-game settings (not part of library.json) -----------------------
   static GameConfig load_config(const std::filesystem::path &config_dir,
                                 const std::string &core_id,
                                 const std::string &content_hash);
   static bool save_config(const std::filesystem::path &config_dir,
                           const std::string &core_id,
                           const std::string &content_hash,
                           const GameConfig &config);
   static std::filesystem::path state_path(const std::filesystem::path &save_dir,
                                           const std::string &content_hash);
};

} // namespace fonetro
