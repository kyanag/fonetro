#include "storage/GameLibrary.hpp"

#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>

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

std::string path_to_utf8(const std::filesystem::path &path)
{
   const std::u8string u8 = path.u8string();
   return std::string(reinterpret_cast<const char *>(u8.data()), u8.size());
}

void write_file(const std::filesystem::path &path, const std::string &text)
{
   std::error_code ec;
   std::filesystem::create_directories(path.parent_path(), ec);
   std::ofstream out(path, std::ios::binary);
   out << text;
}

} // namespace

int main()
{
   const std::filesystem::path temp =
       std::filesystem::temp_directory_path() / "fonetro_game_library_test";
   std::error_code ec;
   std::filesystem::remove_all(temp, ec);
   const std::filesystem::path games_dir = temp / "games" / "sub";
   write_file(games_dir / "tetris.mrp", "mrp-data");
   write_file(games_dir / "demo.jar", "jar-data");
   write_file(games_dir / "readme.txt", "ignore");

   CoreInfo mrp;
   mrp.id = "embed_mrp";
   mrp.supported_extensions = "mrp|MRP";
   CoreInfo j2me;
   j2me.id = "sharpme";
   j2me.supported_extensions = "jar|jad";

   // --- scan_directory: metadata, matching, filtering, dedupe ----------------
   const auto entries = GameLibrary::scan_directory(temp / "games", {mrp, j2me});
   check(entries.size() == 2, "only files supported by a discovered core are indexed");
   bool saw_mrp = false;
   bool saw_jar = false;
   for (const auto &entry : entries) {
      check(!entry.id.empty() && entry.id == entry.content_hash && entry.content_hash.size() == 16,
            "entry id equals 16-char content hash");
      check(entry.source == GameSource::Directory, "scanned entry source is directory");
      check(entry.added_at > 0, "scanned entry has added_at");
      if (entry.name == "tetris") {
         saw_mrp = true;
         check(entry.extension == "mrp" && entry.core_id == "embed_mrp",
               "tetris.mrp matched embed_mrp");
      } else if (entry.name == "demo") {
         saw_jar = true;
         check(entry.extension == "jar" && entry.core_id == "sharpme",
               "demo.jar matched sharpme");
      } else {
         check(false, "unsupported file should not be indexed: " + entry.name);
      }
   }
   check(saw_mrp && saw_jar, "all expected games present");

   // .jad belongs to the same core/tab as .jar.
   write_file(temp / "jad" / "old.jad", "jad-data");
   const auto jad_entries = GameLibrary::scan_directory(temp / "jad", {mrp, j2me});
   check(jad_entries.size() == 1 && jad_entries[0].extension == "jad" &&
             jad_entries[0].core_id == "sharpme",
         "jad resolves to the sharpme core");

   write_file(temp / "dups" / "a.mrp", "same-bytes");
   write_file(temp / "dups" / "b.mrp", "same-bytes");
   const auto deduped = GameLibrary::scan_directory(temp / "dups", {mrp, j2me});
   check(deduped.size() == 1 && deduped[0].name == "a",
         "identical content in one directory is collapsed by id");

   // --- import_file ----------------------------------------------------------
   GameEntry imported;
   std::string error;
   check(GameLibrary::import_file(games_dir / "tetris.mrp", {mrp, j2me}, imported, error),
         "import_file succeeds for regular file");
   check(imported.source == GameSource::FileImport && imported.name == "tetris" &&
             imported.extension == "mrp" && imported.core_id == "embed_mrp" &&
             imported.id == GameLibrary::hash_content(games_dir / "tetris.mrp"),
         "imported entry carries source/hash/extension/core");
   check(!GameLibrary::import_file(games_dir / "missing.mrp", {mrp, j2me}, imported, error) &&
             !error.empty(),
         "import_file rejects missing path");
   check(!GameLibrary::import_file(games_dir / "readme.txt", {mrp, j2me}, imported, error) &&
             !error.empty(),
         "import_file rejects extensions no core supports");

   // --- hash / config / state (unchanged) ------------------------------------
   const std::string hash1 = GameLibrary::hash_content(games_dir / "tetris.mrp");
   const std::string hash2 = GameLibrary::hash_content(games_dir / "demo.jar");
   check(hash1.size() == 16 && hash2.size() == 16 && hash1 != hash2,
         "content hash is stable and distinct");

   GameConfig cfg;
   cfg.keypad_preset = "compact";
   cfg.keypad_visible = false;
   cfg.keypad_mode = KeypadMode::RetroPad;
   cfg.core_options["sharpme_fps"] = "50";
   cfg.core_options["sharpme_dpad"] = "numbers";
   check(GameLibrary::save_config(temp / "config", "sharpme", hash2, cfg),
         "save_config succeeds");
   const auto loaded = GameLibrary::load_config(temp / "config", "sharpme", hash2);
   check(loaded.keypad_preset == "compact" && !loaded.keypad_visible &&
             loaded.keypad_mode == KeypadMode::RetroPad,
         "per-game keypad settings roundtrip");
   check(loaded.core_options.size() == 2 && loaded.core_options.at("sharpme_fps") == "50" &&
             loaded.core_options.at("sharpme_dpad") == "numbers",
         "per-game core options roundtrip");

   const auto state = GameLibrary::state_path(temp / "saves" / hash2, hash2);
   check(state.filename().u8string() == std::u8string(hash2.begin(), hash2.end()) + u8".state",
         "state_path uses content hash");

   // --- sync_directory: add, preserve, prune ---------------------------------
   GameLibraryData library;
   LibrarySource games_source{GameSource::Directory, path_to_utf8(temp / "games")};
   library.sources.push_back(games_source);
   GameLibrary::sync_directory(library, games_source, {mrp, j2me});
   check(library.games.size() == 2, "sync adds scanned supported games");

   GameEntry *tetris = library.find_by_content_hash(hash1);
   check(tetris != nullptr, "sync entry findable by content hash");
   if (tetris != nullptr) {
      tetris->name = "Tetris Custom";
      tetris->icon = "cover:tetris";
      tetris->last_played_at = 123456;
      tetris->core_id = "manual_core";
   }
   write_file(games_dir / "new.jar", "new-jar-data");
   GameLibrary::sync_directory(library, games_source, {mrp, j2me});
   check(library.games.size() == 3, "sync adds new file");
   tetris = library.find_by_content_hash(hash1);
   check(tetris != nullptr && tetris->name == "Tetris Custom" &&
             tetris->icon == "cover:tetris" && tetris->last_played_at == 123456 &&
             tetris->core_id == "manual_core",
         "rescan preserves custom name/icon/last_played/bound core");
   const GameEntry *new_jar = library.find_by_content_hash(
       GameLibrary::hash_content(games_dir / "new.jar"));
   check(new_jar != nullptr && new_jar->core_id == "sharpme" && new_jar->name == "new",
         "new jar resolved to sharpme");

   std::filesystem::remove(games_dir / "demo.jar", ec);
   GameLibrary::sync_directory(library, games_source, {mrp, j2me});
   check(library.games.size() == 2 && library.find_by_content_hash(hash2) == nullptr,
         "sync prunes directory entries whose file disappeared");

   // FileImport entries are not owned by the directory source and survive.
   GameEntry outside;
   write_file(temp / "outside" / "keep.mrp", "keep-data");
   check(GameLibrary::import_file(temp / "outside" / "keep.mrp", {mrp, j2me}, outside, error),
         "import outside file");
   GameLibrary::upsert(library, outside);
   std::filesystem::remove(temp / "outside" / "keep.mrp", ec);
   GameLibrary::sync_directory(library, games_source, {mrp, j2me});
   check(library.find_by_id(outside.id) != nullptr,
         "sync keeps non-directory entries even when their file is gone");

   // --- JSON persistence roundtrip (escapes, UTF-8, sources) -----------------
   library.sources.push_back(LibrarySource{GameSource::SafUri, "content://tree/primary%3Aroms"});
   GameEntry special;
   special.id = special.content_hash = "0123456789abcdef";
   special.name = "Quote\" Backslash\\ Newline\n Tab\t 俄罗斯方块 \xF0\x9F\x8E\xAE";
   special.extension = "jar";
   special.path = "C:\\roms\\special \"game\" 中文.jar";
   special.core_id = "sharpme";
   special.icon = "cover/special.png";
   special.source = GameSource::FileImport;
   special.added_at = 111;
   special.last_played_at = 222;
   GameLibrary::upsert(library, special);

   const std::string serialized = GameLibrary::serialize(library);
   GameLibraryData parsed;
   error.clear();
   check(GameLibrary::deserialize(serialized, parsed, error), "serialized library parses");
   check(parsed.version == GameLibrary::kFormatVersion, "format version roundtrip");
   check(parsed.sources.size() == 2 && parsed.sources[1].type == GameSource::SafUri &&
             parsed.sources[1].location == "content://tree/primary%3Aroms",
         "library sources roundtrip");
   check(parsed.games.size() == library.games.size(), "all games roundtrip");
   const GameEntry *special_loaded = parsed.find_by_id(special.id);
   check(special_loaded != nullptr && special_loaded->name == special.name &&
             special_loaded->path == special.path && special_loaded->icon == special.icon &&
             special_loaded->source == GameSource::FileImport &&
             special_loaded->added_at == 111 && special_loaded->last_played_at == 222,
         "escaped/UTF-8 strings and timestamps roundtrip");
   check(GameLibrary::serialize(parsed) == serialized, "serialization is deterministic");

   // --- JSON defaults, unicode escapes and validation ------------------------
   GameLibraryData minimal;
   check(GameLibrary::deserialize(
             R"({"games":[{"id":"abc","path":"p.mrp","name":"\u4e2d\u6587\ud83c\udfae"}]})",
             minimal, error),
         "minimal library with defaults parses");
   check(minimal.version == 1 && minimal.sources.empty() && minimal.games.size() == 1 &&
             minimal.games[0].content_hash == "abc" &&
             minimal.games[0].source == GameSource::Directory &&
             minimal.games[0].name == "\xE4\xB8\xAD\xE6\x96\x87\xF0\x9F\x8E\xAE",
         "missing optional fields default; \\u escapes decode to UTF-8");

   GameLibraryData rejected;
   check(!GameLibrary::deserialize("not json", rejected, error), "garbage JSON rejected");
   check(!GameLibrary::deserialize("{\"version\":2,\"games\":[]}", rejected, error),
         "unsupported version rejected");
   check(!GameLibrary::deserialize("{\"version\":1,\"games\":{}}", rejected, error),
         "wrong field type rejected");
   check(!GameLibrary::deserialize("{\"version\":1,\"games\":[{\"name\":\"x\"}]}", rejected, error),
         "game without path rejected");
   check(!GameLibrary::deserialize("{\"version\":1,\"games\":[]} trailing", rejected, error),
         "trailing data rejected");
   check(!GameLibrary::deserialize(
             "{\"version\":1,\"games\":[{\"id\":\"a\",\"path\":\"p\",\"source\":\"bogus\"}]}",
             rejected, error),
         "unknown game source rejected");

   // --- load/save atomic file behavior ---------------------------------------
   const std::filesystem::path library_file = temp / "state" / "library.json";
   GameLibraryData missing;
   error.clear();
   check(GameLibrary::load(library_file, missing, error) && missing.games.empty() &&
             missing.version == 1,
         "missing library file loads as empty library");
   check(GameLibrary::save(library_file, library, error), "save creates directories and file");
   check(!std::filesystem::exists(std::filesystem::path(library_file.string() + ".tmp")),
         "save leaves no temp file");
   GameLibraryData reloaded;
   check(GameLibrary::load(library_file, reloaded, error), "saved library loads");
   check(GameLibrary::serialize(reloaded) == serialized, "file roundtrip matches memory");

   GameLibraryData smaller;
   smaller.games.push_back(minimal.games[0]);
   check(GameLibrary::save(library_file, smaller, error), "save overwrites existing file");
   GameLibraryData overwritten;
   check(GameLibrary::load(library_file, overwritten, error) && overwritten.games.size() == 1 &&
             overwritten.games[0].id == "abc",
         "overwritten library reflects new contents");

   write_file(library_file, "{ broken");
   GameLibraryData broken;
   error.clear();
   check(!GameLibrary::load(library_file, broken, error) && !error.empty(),
         "corrupt library file reports an error");

   // --- source enum helpers ---------------------------------------------------
   for (GameSource source : {GameSource::Directory, GameSource::FileImport, GameSource::SafUri}) {
      GameSource roundtrip = GameSource::Directory;
      check(parse_game_source(to_string(source), roundtrip) && roundtrip == source,
            "game source string roundtrip");
   }
   GameSource invalid = GameSource::Directory;
   check(!parse_game_source("network", invalid), "unknown source string rejected");

   std::filesystem::remove_all(temp, ec);
   if (g_failures == 0) {
      std::cout << "PASS: game library scan, import, JSON persistence and per-game config\n";
   }
   return g_failures == 0 ? 0 : 1;
}
