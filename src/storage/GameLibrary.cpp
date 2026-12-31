#include "GameLibrary.hpp"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <ctime>
#include <fstream>
#include <map>
#include <sstream>
#include <unordered_set>
#include <utility>

namespace fonetro {

namespace {

std::string to_lower(std::string s)
{
   std::transform(s.begin(), s.end(), s.begin(),
                  [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
   return s;
}

std::string trim(const std::string &s)
{
   const auto first = s.find_first_not_of(" \t\r\n");
   if (first == std::string::npos) return {};
   const auto last = s.find_last_not_of(" \t\r\n");
   return s.substr(first, last - first + 1);
}

std::string path_to_utf8(const std::filesystem::path &path)
{
   const std::u8string u8 = path.u8string();
   return std::string(reinterpret_cast<const char *>(u8.data()), u8.size());
}

std::filesystem::path path_from_utf8(const std::string &text)
{
   return std::filesystem::path(
       std::u8string(reinterpret_cast<const char8_t *>(text.data()), text.size()));
}

int64_t now_seconds()
{
   return static_cast<int64_t>(std::time(nullptr));
}

bool path_is_under(const std::string &entry_path, const std::filesystem::path &directory)
{
   if (entry_path.empty()) {
      return false;
   }
   const auto rel = path_from_utf8(entry_path).lexically_normal().lexically_relative(
       directory.lexically_normal());
   if (rel.empty()) {
      return false;
   }
   const auto first = rel.begin();
   return first != rel.end() && *first != "..";
}

// --- Minimal JSON value / parser / writer ----------------------------------
// The library file uses a small, fixed schema. Keeping a tiny self-contained
// JSON implementation avoids adding a bundled third-party dependency across
// Windows/Linux/Android builds. Only integers are accepted as numbers because
// the library schema has no floating-point fields.

struct JsonValue {
   enum class Type { Null, Bool, Int, String, Array, Object };
   Type type = Type::Null;
   bool boolean = false;
   int64_t integer = 0;
   std::string string;
   std::vector<JsonValue> array;
   std::map<std::string, JsonValue, std::less<>> object;

   const JsonValue *find(std::string_view key) const
   {
      if (type != Type::Object) {
         return nullptr;
      }
      const auto it = object.find(key);
      return it == object.end() ? nullptr : &it->second;
   }
};

JsonValue make_string(std::string value)
{
   JsonValue v;
   v.type = JsonValue::Type::String;
   v.string = std::move(value);
   return v;
}

JsonValue make_int(int64_t value)
{
   JsonValue v;
   v.type = JsonValue::Type::Int;
   v.integer = value;
   return v;
}

void append_utf8(uint32_t cp, std::string &out)
{
   if (cp <= 0x7F) {
      out.push_back(static_cast<char>(cp));
   } else if (cp <= 0x7FF) {
      out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
      out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
   } else if (cp <= 0xFFFF) {
      out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
      out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
      out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
   } else {
      out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
      out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
      out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
      out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
   }
}

class JsonParser {
public:
   explicit JsonParser(std::string_view text) : text_(text) {}

   bool parse(JsonValue &out, std::string &error)
   {
      skip_ws();
      if (!parse_value(out, 0)) {
         error = error_;
         return false;
      }
      skip_ws();
      if (pos_ != text_.size()) {
         fail("trailing characters after JSON value");
         error = error_;
         return false;
      }
      return true;
   }

private:
   bool fail(const char *message)
   {
      if (error_.empty()) {
         error_ = std::string(message) + " at byte " + std::to_string(pos_);
      }
      return false;
   }

   void skip_ws()
   {
      while (pos_ < text_.size()) {
         const char c = text_[pos_];
         if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
            ++pos_;
         } else {
            break;
         }
      }
   }

   bool parse_value(JsonValue &out, int depth)
   {
      if (depth > 64) {
         return fail("JSON nesting too deep");
      }
      skip_ws();
      if (pos_ >= text_.size()) {
         return fail("unexpected end of JSON");
      }
      const char c = text_[pos_];
      if (c == '{') {
         return parse_object(out, depth);
      }
      if (c == '[') {
         return parse_array(out, depth);
      }
      if (c == '"') {
         out = JsonValue{};
         out.type = JsonValue::Type::String;
         return parse_string(out.string);
      }
      if (c == 't') {
         if (text_.compare(pos_, 4, "true") != 0) {
            return fail("invalid literal");
         }
         pos_ += 4;
         out = JsonValue{};
         out.type = JsonValue::Type::Bool;
         out.boolean = true;
         return true;
      }
      if (c == 'f') {
         if (text_.compare(pos_, 5, "false") != 0) {
            return fail("invalid literal");
         }
         pos_ += 5;
         out = JsonValue{};
         out.type = JsonValue::Type::Bool;
         out.boolean = false;
         return true;
      }
      if (c == 'n') {
         if (text_.compare(pos_, 4, "null") != 0) {
            return fail("invalid literal");
         }
         pos_ += 4;
         out = JsonValue{};
         return true;
      }
      if (c == '-' || std::isdigit(static_cast<unsigned char>(c))) {
         return parse_number(out);
      }
      return fail("unexpected character");
   }

   bool parse_number(JsonValue &out)
   {
      bool negative = false;
      if (text_[pos_] == '-') {
         negative = true;
         ++pos_;
      }
      if (pos_ >= text_.size() || !std::isdigit(static_cast<unsigned char>(text_[pos_]))) {
         return fail("invalid number");
      }
      const uint64_t limit = negative ? 9223372036854775808ull : 9223372036854775807ull;
      uint64_t value = 0;
      while (pos_ < text_.size() && std::isdigit(static_cast<unsigned char>(text_[pos_]))) {
         const unsigned digit = static_cast<unsigned>(text_[pos_] - '0');
         if (value > (limit - digit) / 10) {
            return fail("integer out of range");
         }
         value = value * 10 + digit;
         ++pos_;
      }
      if (pos_ < text_.size() && (text_[pos_] == '.' || text_[pos_] == 'e' || text_[pos_] == 'E')) {
         return fail("non-integer numbers are not supported");
      }
      out = JsonValue{};
      out.type = JsonValue::Type::Int;
      if (negative) {
         out.integer = value == 9223372036854775808ull
                           ? INT64_MIN
                           : -static_cast<int64_t>(value);
      } else {
         out.integer = static_cast<int64_t>(value);
      }
      return true;
   }

   static int hex_digit(char c)
   {
      if (c >= '0' && c <= '9') return c - '0';
      if (c >= 'a' && c <= 'f') return c - 'a' + 10;
      if (c >= 'A' && c <= 'F') return c - 'A' + 10;
      return -1;
   }

   bool parse_hex4(uint32_t &out)
   {
      if (pos_ + 4 > text_.size()) {
         return fail("truncated unicode escape");
      }
      uint32_t value = 0;
      for (int i = 0; i < 4; ++i) {
         const int digit = hex_digit(text_[pos_ + static_cast<size_t>(i)]);
         if (digit < 0) {
            return fail("invalid unicode escape");
         }
         value = value * 16 + static_cast<uint32_t>(digit);
      }
      pos_ += 4;
      out = value;
      return true;
   }

   bool parse_string(std::string &out)
   {
      out.clear();
      if (pos_ >= text_.size() || text_[pos_] != '"') {
         return fail("expected string");
      }
      ++pos_;
      while (pos_ < text_.size()) {
         const unsigned char c = static_cast<unsigned char>(text_[pos_]);
         if (c == '"') {
            ++pos_;
            return true;
         }
         if (c == '\\') {
            ++pos_;
            if (pos_ >= text_.size()) {
               return fail("unterminated escape");
            }
            const char esc = text_[pos_++];
            switch (esc) {
            case '"': out.push_back('"'); break;
            case '\\': out.push_back('\\'); break;
            case '/': out.push_back('/'); break;
            case 'b': out.push_back('\b'); break;
            case 'f': out.push_back('\f'); break;
            case 'n': out.push_back('\n'); break;
            case 'r': out.push_back('\r'); break;
            case 't': out.push_back('\t'); break;
            case 'u': {
               uint32_t cp = 0;
               if (!parse_hex4(cp)) {
                  return false;
               }
               if (cp >= 0xD800 && cp <= 0xDBFF) {
                  if (pos_ + 2 > text_.size() || text_[pos_] != '\\' || text_[pos_ + 1] != 'u') {
                     return fail("unpaired high surrogate");
                  }
                  pos_ += 2;
                  uint32_t low = 0;
                  if (!parse_hex4(low)) {
                     return false;
                  }
                  if (low < 0xDC00 || low > 0xDFFF) {
                     return fail("invalid low surrogate");
                  }
                  cp = 0x10000 + ((cp - 0xD800) << 10) + (low - 0xDC00);
               } else if (cp >= 0xDC00 && cp <= 0xDFFF) {
                  return fail("unpaired low surrogate");
               }
               append_utf8(cp, out);
               break;
            }
            default:
               return fail("invalid escape");
            }
         } else if (c < 0x20) {
            return fail("unescaped control character in string");
         } else {
            out.push_back(static_cast<char>(c));
            ++pos_;
         }
      }
      return fail("unterminated string");
   }

   bool parse_array(JsonValue &out, int depth)
   {
      out = JsonValue{};
      out.type = JsonValue::Type::Array;
      ++pos_; // '['
      skip_ws();
      if (pos_ < text_.size() && text_[pos_] == ']') {
         ++pos_;
         return true;
      }
      while (true) {
         JsonValue item;
         if (!parse_value(item, depth + 1)) {
            return false;
         }
         out.array.push_back(std::move(item));
         skip_ws();
         if (pos_ >= text_.size()) {
            return fail("unterminated array");
         }
         if (text_[pos_] == ']') {
            ++pos_;
            return true;
         }
         if (text_[pos_] != ',') {
            return fail("expected ',' or ']'");
         }
         ++pos_;
      }
   }

   bool parse_object(JsonValue &out, int depth)
   {
      out = JsonValue{};
      out.type = JsonValue::Type::Object;
      ++pos_; // '{'
      skip_ws();
      if (pos_ < text_.size() && text_[pos_] == '}') {
         ++pos_;
         return true;
      }
      while (true) {
         skip_ws();
         if (pos_ >= text_.size() || text_[pos_] != '"') {
            return fail("expected object key string");
         }
         std::string key;
         if (!parse_string(key)) {
            return false;
         }
         skip_ws();
         if (pos_ >= text_.size() || text_[pos_] != ':') {
            return fail("expected ':' after object key");
         }
         ++pos_;
         JsonValue value;
         if (!parse_value(value, depth + 1)) {
            return false;
         }
         out.object.insert_or_assign(std::move(key), std::move(value));
         skip_ws();
         if (pos_ >= text_.size()) {
            return fail("unterminated object");
         }
         if (text_[pos_] == '}') {
            ++pos_;
            return true;
         }
         if (text_[pos_] != ',') {
            return fail("expected ',' or '}'");
         }
         ++pos_;
      }
   }

   std::string_view text_;
   size_t pos_ = 0;
   std::string error_;
};

void append_json_string(const std::string &text, std::string &out)
{
   static const char *hex = "0123456789abcdef";
   out.push_back('"');
   for (const unsigned char c : text) {
      switch (c) {
      case '"': out += "\\\""; break;
      case '\\': out += "\\\\"; break;
      case '\b': out += "\\b"; break;
      case '\f': out += "\\f"; break;
      case '\n': out += "\\n"; break;
      case '\r': out += "\\r"; break;
      case '\t': out += "\\t"; break;
      default:
         if (c < 0x20) {
            out += "\\u00";
            out.push_back(hex[(c >> 4) & 0x0F]);
            out.push_back(hex[c & 0x0F]);
         } else {
            out.push_back(static_cast<char>(c));
         }
         break;
      }
   }
   out.push_back('"');
}

void append_indent(std::string &out, int depth)
{
   out.append(static_cast<size_t>(depth) * 2, ' ');
}

void dump_json(const JsonValue &value, std::string &out, int depth)
{
   switch (value.type) {
   case JsonValue::Type::Null:
      out += "null";
      break;
   case JsonValue::Type::Bool:
      out += value.boolean ? "true" : "false";
      break;
   case JsonValue::Type::Int:
      out += std::to_string(value.integer);
      break;
   case JsonValue::Type::String:
      append_json_string(value.string, out);
      break;
   case JsonValue::Type::Array:
      if (value.array.empty()) {
         out += "[]";
         break;
      }
      out += "[\n";
      for (size_t i = 0; i < value.array.size(); ++i) {
         append_indent(out, depth + 1);
         dump_json(value.array[i], out, depth + 1);
         if (i + 1 < value.array.size()) {
            out.push_back(',');
         }
         out.push_back('\n');
      }
      append_indent(out, depth);
      out.push_back(']');
      break;
   case JsonValue::Type::Object:
      if (value.object.empty()) {
         out += "{}";
         break;
      }
      out += "{\n";
      size_t index = 0;
      for (const auto &[key, child] : value.object) {
         append_indent(out, depth + 1);
         append_json_string(key, out);
         out += ": ";
         dump_json(child, out, depth + 1);
         if (++index < value.object.size()) {
            out.push_back(',');
         }
         out.push_back('\n');
      }
      append_indent(out, depth);
      out.push_back('}');
      break;
   }
}

// --- Schema helpers --------------------------------------------------------

bool read_string_field(const JsonValue &object, std::string_view key, std::string &out,
                       bool required, const std::string &context, std::string &error)
{
   const JsonValue *value = object.find(key);
   if (value == nullptr) {
      if (required) {
         error = context + ": missing \"" + std::string(key) + "\"";
         return false;
      }
      return true;
   }
   if (value->type != JsonValue::Type::String) {
      error = context + ": \"" + std::string(key) + "\" must be a string";
      return false;
   }
   out = value->string;
   return true;
}

bool read_int_field(const JsonValue &object, std::string_view key, int64_t &out,
                    bool required, const std::string &context, std::string &error)
{
   const JsonValue *value = object.find(key);
   if (value == nullptr) {
      if (required) {
         error = context + ": missing \"" + std::string(key) + "\"";
         return false;
      }
      return true;
   }
   if (value->type != JsonValue::Type::Int) {
      error = context + ": \"" + std::string(key) + "\" must be an integer";
      return false;
   }
   out = value->integer;
   return true;
}

} // namespace

const char *to_string(GameSource source)
{
   switch (source) {
   case GameSource::Directory: return "directory";
   case GameSource::FileImport: return "file_import";
   case GameSource::SafUri: return "saf_uri";
   }
   return "directory";
}

bool parse_game_source(std::string_view text, GameSource &out)
{
   if (text == "directory") {
      out = GameSource::Directory;
      return true;
   }
   if (text == "file_import") {
      out = GameSource::FileImport;
      return true;
   }
   if (text == "saf_uri") {
      out = GameSource::SafUri;
      return true;
   }
   return false;
}

const GameEntry *GameLibraryData::find_by_id(std::string_view id) const
{
   if (id.empty()) {
      return nullptr;
   }
   for (const auto &game : games) {
      if (game.id == id) {
         return &game;
      }
   }
   return nullptr;
}

GameEntry *GameLibraryData::find_by_id(std::string_view id)
{
   if (id.empty()) {
      return nullptr;
   }
   for (auto &game : games) {
      if (game.id == id) {
         return &game;
      }
   }
   return nullptr;
}

const GameEntry *GameLibraryData::find_by_content_hash(std::string_view hash) const
{
   if (hash.empty()) {
      return nullptr;
   }
   for (const auto &game : games) {
      if (game.content_hash == hash) {
         return &game;
      }
   }
   return nullptr;
}

GameEntry *GameLibraryData::find_by_content_hash(std::string_view hash)
{
   if (hash.empty()) {
      return nullptr;
   }
   for (auto &game : games) {
      if (game.content_hash == hash) {
         return &game;
      }
   }
   return nullptr;
}

std::string GameLibrary::hash_content(const std::filesystem::path &path)
{
   uint64_t h = 14695981039346656037ull;
   std::ifstream file(path, std::ios::binary);
   if (file) {
      char buffer[4096];
      while (file.read(buffer, sizeof(buffer)) || file.gcount() > 0) {
         for (std::streamsize i = 0; i < file.gcount(); ++i) {
            h ^= static_cast<unsigned char>(buffer[i]);
            h *= 1099511628211ull;
         }
      }
   } else {
      const std::u8string u8 = path.u8string();
      for (char c : std::string(reinterpret_cast<const char *>(u8.data()), u8.size())) {
         h ^= static_cast<unsigned char>(c);
         h *= 1099511628211ull;
      }
   }
   char out[17];
   std::snprintf(out, sizeof(out), "%016llx", static_cast<unsigned long long>(h));
   return out;
}

std::string GameLibrary::extension_of(const std::filesystem::path &path)
{
   std::string extension = to_lower(path_to_utf8(path.extension()));
   if (!extension.empty() && extension.front() == '.') {
      extension.erase(extension.begin());
   }
   return extension;
}

std::string GameLibrary::resolve_core_id(std::string_view extension,
                                         const std::vector<CoreInfo> &cores)
{
   const std::string ext(extension);
   for (const auto &core : cores) {
      if (supports_extension(core, ext)) {
         return core.id;
      }
   }
   return {};
}

std::vector<GameEntry> GameLibrary::scan_directory(const std::filesystem::path &directory,
                                                   const std::vector<CoreInfo> &cores)
{
   std::vector<GameEntry> entries;
   std::unordered_set<std::string> seen_ids;
   std::error_code ec;
   if (!std::filesystem::is_directory(directory, ec)) {
      return entries;
   }
   const int64_t now = now_seconds();
   for (const auto &item : std::filesystem::recursive_directory_iterator(directory, ec)) {
      if (!item.is_regular_file(ec)) {
         continue;
      }
      GameEntry entry;
      entry.path = path_to_utf8(item.path());
      entry.name = path_to_utf8(item.path().stem());
      entry.extension = extension_of(item.path());
      // Only content supported by a discovered core enters the library.
      // Extension support is data-driven from .info/valid_extensions, so
      // installing another core automatically widens what is collected.
      entry.core_id = resolve_core_id(entry.extension, cores);
      if (entry.core_id.empty()) {
         continue;
      }
      entry.content_hash = hash_content(item.path());
      entry.id = entry.content_hash;
      if (!seen_ids.insert(entry.id).second) {
         continue; // identical content already indexed from the first path
      }
      entry.source = GameSource::Directory;
      entry.added_at = now;
      entries.push_back(std::move(entry));
   }
   std::sort(entries.begin(), entries.end(), [](const GameEntry &a, const GameEntry &b) {
      return a.name < b.name || (a.name == b.name && a.path < b.path);
   });
   return entries;
}

bool GameLibrary::import_file(const std::filesystem::path &file,
                              const std::vector<CoreInfo> &cores,
                              GameEntry &out,
                              std::string &error)
{
   std::error_code ec;
   if (!std::filesystem::is_regular_file(file, ec)) {
      error = "not a regular file: " + path_to_utf8(file);
      return false;
   }
   GameEntry entry;
   entry.path = path_to_utf8(file);
   entry.name = path_to_utf8(file.stem());
   entry.extension = extension_of(file);
   entry.core_id = resolve_core_id(entry.extension, cores);
   if (entry.core_id.empty()) {
      error = entry.extension.empty() ? "file has no extension"
                                      : "no installed core supports ." + entry.extension;
      return false;
   }
   entry.content_hash = hash_content(file);
   entry.id = entry.content_hash;
   entry.source = GameSource::FileImport;
   entry.added_at = now_seconds();
   out = std::move(entry);
   return true;
}

void GameLibrary::sync_directory(GameLibraryData &library,
                                 const LibrarySource &source,
                                 const std::vector<CoreInfo> &cores)
{
   if (source.type != GameSource::Directory || source.location.empty()) {
      return;
   }
   const std::filesystem::path directory = path_from_utf8(source.location);
   std::error_code ec;
   if (!std::filesystem::is_directory(directory, ec)) {
      return;
   }
   const std::vector<GameEntry> scanned = scan_directory(directory, cores);
   std::unordered_set<std::string> scanned_ids;
   scanned_ids.reserve(scanned.size());
   for (const auto &entry : scanned) {
      scanned_ids.insert(entry.id);
   }

   for (const auto &fresh : scanned) {
      GameEntry *existing = library.find_by_id(fresh.id);
      if (existing == nullptr) {
         library.games.push_back(fresh);
         continue;
      }
      if (existing->added_at == 0) {
         existing->added_at = fresh.added_at;
      }
      existing->content_hash = fresh.content_hash;
      existing->extension = fresh.extension;
      existing->path = fresh.path;
      existing->source = GameSource::Directory;
      if (existing->name.empty()) {
         existing->name = fresh.name;
      }
      if (existing->core_id.empty()) {
         existing->core_id = fresh.core_id;
      }
      // added_at, last_played_at, icon, custom name and bound core_id survive.
   }

   library.games.erase(
       std::remove_if(library.games.begin(), library.games.end(),
                      [&](const GameEntry &entry) {
                         return entry.source == GameSource::Directory &&
                                scanned_ids.find(entry.id) == scanned_ids.end() &&
                                path_is_under(entry.path, directory);
                      }),
       library.games.end());
}

void GameLibrary::upsert(GameLibraryData &library, GameEntry entry)
{
   if (entry.id.empty()) {
      entry.id = entry.content_hash;
   }
   if (entry.content_hash.empty()) {
      entry.content_hash = entry.id;
   }
   if (GameEntry *existing = library.find_by_id(entry.id)) {
      if (entry.added_at == 0) {
         entry.added_at = existing->added_at;
      }
      if (entry.last_played_at == 0) {
         entry.last_played_at = existing->last_played_at;
      }
      if (entry.name.empty()) {
         entry.name = existing->name;
      }
      if (entry.icon.empty()) {
         entry.icon = existing->icon;
      }
      if (entry.core_id.empty()) {
         entry.core_id = existing->core_id;
      }
      *existing = std::move(entry);
   } else {
      library.games.push_back(std::move(entry));
   }
}

std::string GameLibrary::serialize(const GameLibraryData &library)
{
   JsonValue root;
   root.type = JsonValue::Type::Object;
   root.object["version"] = make_int(kFormatVersion);

   JsonValue sources;
   sources.type = JsonValue::Type::Array;
   for (const auto &source : library.sources) {
      JsonValue item;
      item.type = JsonValue::Type::Object;
      item.object["type"] = make_string(to_string(source.type));
      item.object["location"] = make_string(source.location);
      sources.array.push_back(std::move(item));
   }
   root.object["sources"] = std::move(sources);

   JsonValue games;
   games.type = JsonValue::Type::Array;
   for (const auto &game : library.games) {
      JsonValue item;
      item.type = JsonValue::Type::Object;
      item.object["id"] = make_string(game.id);
      item.object["content_hash"] = make_string(game.content_hash);
      item.object["name"] = make_string(game.name);
      item.object["extension"] = make_string(game.extension);
      item.object["path"] = make_string(game.path);
      item.object["core_id"] = make_string(game.core_id);
      item.object["icon"] = make_string(game.icon);
      item.object["source"] = make_string(to_string(game.source));
      item.object["added_at"] = make_int(game.added_at);
      item.object["last_played_at"] = make_int(game.last_played_at);
      games.array.push_back(std::move(item));
   }
   root.object["games"] = std::move(games);

   std::string out;
   dump_json(root, out, 0);
   out.push_back('\n');
   return out;
}

bool GameLibrary::deserialize(std::string_view text, GameLibraryData &out,
                              std::string &error)
{
   JsonValue root;
   JsonParser parser(text);
   if (!parser.parse(root, error)) {
      return false;
   }
   if (root.type != JsonValue::Type::Object) {
      error = "library root must be a JSON object";
      return false;
   }

   GameLibraryData library;
   int64_t version = kFormatVersion;
   if (!read_int_field(root, "version", version, false, "library", error)) {
      return false;
   }
   if (version != kFormatVersion) {
      error = "unsupported library version " + std::to_string(version);
      return false;
   }
   library.version = static_cast<int>(version);

   if (const JsonValue *sources = root.find("sources")) {
      if (sources->type != JsonValue::Type::Array) {
         error = "library: \"sources\" must be an array";
         return false;
      }
      for (size_t i = 0; i < sources->array.size(); ++i) {
         const JsonValue &item = sources->array[i];
         const std::string context = "sources[" + std::to_string(i) + "]";
         if (item.type != JsonValue::Type::Object) {
            error = context + " must be an object";
            return false;
         }
         LibrarySource source;
         std::string type;
         if (!read_string_field(item, "type", type, true, context, error)) {
            return false;
         }
         if (!parse_game_source(type, source.type)) {
            error = context + ": unknown source type \"" + type + "\"";
            return false;
         }
         if (!read_string_field(item, "location", source.location, true, context, error)) {
            return false;
         }
         library.sources.push_back(std::move(source));
      }
   }

   if (const JsonValue *games = root.find("games")) {
      if (games->type != JsonValue::Type::Array) {
         error = "library: \"games\" must be an array";
         return false;
      }
      for (size_t i = 0; i < games->array.size(); ++i) {
         const JsonValue &item = games->array[i];
         const std::string context = "games[" + std::to_string(i) + "]";
         if (item.type != JsonValue::Type::Object) {
            error = context + " must be an object";
            return false;
         }
         GameEntry game;
         if (!read_string_field(item, "id", game.id, false, context, error) ||
             !read_string_field(item, "content_hash", game.content_hash, false, context, error) ||
             !read_string_field(item, "name", game.name, false, context, error) ||
             !read_string_field(item, "extension", game.extension, false, context, error) ||
             !read_string_field(item, "path", game.path, true, context, error) ||
             !read_string_field(item, "core_id", game.core_id, false, context, error) ||
             !read_string_field(item, "icon", game.icon, false, context, error) ||
             !read_int_field(item, "added_at", game.added_at, false, context, error) ||
             !read_int_field(item, "last_played_at", game.last_played_at, false, context, error)) {
            return false;
         }
         if (game.id.empty()) {
            game.id = game.content_hash;
         }
         if (game.content_hash.empty()) {
            game.content_hash = game.id;
         }
         if (game.id.empty()) {
            error = context + ": missing \"id\"/\"content_hash\"";
            return false;
         }
         if (const JsonValue *source = item.find("source")) {
            if (source->type != JsonValue::Type::String ||
                !parse_game_source(source->string, game.source)) {
               error = context + ": invalid \"source\"";
               return false;
            }
         }
         library.games.push_back(std::move(game));
      }
   }

   out = std::move(library);
   return true;
}

bool GameLibrary::load(const std::filesystem::path &path, GameLibraryData &out,
                       std::string &error)
{
   std::ifstream file(path, std::ios::binary);
   if (!file) {
      std::error_code ec;
      if (!std::filesystem::exists(path, ec)) {
         out = GameLibraryData{};
         return true; // missing file = fresh empty library
      }
      error = "cannot open library file: " + path_to_utf8(path);
      return false;
   }
   std::ostringstream buffer;
   buffer << file.rdbuf();
   if (file.bad()) {
      error = "failed reading library file: " + path_to_utf8(path);
      return false;
   }
   std::string parse_error;
   if (!deserialize(buffer.str(), out, parse_error)) {
      error = path_to_utf8(path) + ": " + parse_error;
      return false;
   }
   return true;
}

bool GameLibrary::save(const std::filesystem::path &path,
                       const GameLibraryData &library,
                       std::string &error)
{
   std::error_code ec;
   if (!path.parent_path().empty()) {
      std::filesystem::create_directories(path.parent_path(), ec);
   }
   if (ec) {
      error = "cannot create library directory: " + ec.message();
      return false;
   }

   const std::string text = serialize(library);
   std::filesystem::path temp = path;
   temp += ".tmp";
   {
      std::ofstream file(temp, std::ios::binary | std::ios::trunc);
      if (!file) {
         error = "cannot write temporary library file: " + path_to_utf8(temp);
         return false;
      }
      file.write(text.data(), static_cast<std::streamsize>(text.size()));
      file.flush();
      if (!file) {
         error = "failed writing temporary library file: " + path_to_utf8(temp);
         std::error_code remove_ec;
         std::filesystem::remove(temp, remove_ec);
         return false;
      }
   }

   std::filesystem::rename(temp, path, ec);
   if (ec) {
      // Some platforms refuse to replace an existing target; fall back to
      // remove + rename while keeping the fully written temp file.
      std::error_code remove_ec;
      std::filesystem::remove(path, remove_ec);
      ec.clear();
      std::filesystem::rename(temp, path, ec);
   }
   if (ec) {
      std::error_code remove_ec;
      std::filesystem::remove(temp, remove_ec);
      error = "cannot replace library file: " + path_to_utf8(path);
      return false;
   }
   return true;
}

GameConfig GameLibrary::load_config(const std::filesystem::path &config_dir,
                                    const std::string &core_id,
                                    const std::string &content_hash)
{
   GameConfig config;
   const auto path = config_dir / core_id / (content_hash + ".cfg");
   std::ifstream file(path);
   if (!file) {
      return config;
   }
   std::string line;
   while (std::getline(file, line)) {
      const std::string trimmed = trim(line);
      if (trimmed.empty() || trimmed[0] == '#') continue;
      const auto eq = trimmed.find('=');
      if (eq == std::string::npos) continue;
      const std::string key = trim(trimmed.substr(0, eq));
      const std::string value = trim(trimmed.substr(eq + 1));
      if (key == "keypad_preset") config.keypad_preset = value;
      else if (key == "keypad_visible") config.keypad_visible = (value == "1" || value == "true");
      else if (key == "keypad_mode") {
         config.keypad_mode = (value == "retropad") ? KeypadMode::RetroPad : KeypadMode::Keyboard;
      } else if (key.compare(0, 7, "option.") == 0 && key.size() > 7) {
         config.core_options[key.substr(7)] = value;
      }
   }
   return config;
}

bool GameLibrary::save_config(const std::filesystem::path &config_dir,
                              const std::string &core_id,
                              const std::string &content_hash,
                              const GameConfig &config)
{
   const auto path = config_dir / core_id / (content_hash + ".cfg");
   std::error_code ec;
   std::filesystem::create_directories(path.parent_path(), ec);
   std::ofstream file(path, std::ios::binary | std::ios::trunc);
   if (!file) return false;
   file << "keypad_preset=" << config.keypad_preset << '\n'
        << "keypad_visible=" << (config.keypad_visible ? 1 : 0) << '\n'
        << "keypad_mode=" << (config.keypad_mode == KeypadMode::Keyboard ? "keyboard" : "retropad")
        << '\n';
   for (const auto &[key, value] : config.core_options) {
      file << "option." << key << '=' << value << '\n';
   }
   return static_cast<bool>(file);
}

std::filesystem::path GameLibrary::state_path(const std::filesystem::path &save_dir,
                                              const std::string &content_hash)
{
   return save_dir / (content_hash + ".state");
}

} // namespace fonetro
