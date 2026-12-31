#pragma once

#include "storage/GameLibrary.hpp"

#include <SDL3/SDL.h>

#include <cstddef>
#include <filesystem>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>

namespace fonetro {

// Pure path logic for locating a cover image for a library entry (T5.3).
// Lookup priority: GameEntry::icon (direct path or covers-dir key), content
// hash, display name, then an image sitting next to the content file.
class CoverResolver {
public:
   CoverResolver() = default;
   explicit CoverResolver(std::filesystem::path covers_dir)
       : covers_dir_(std::move(covers_dir)) {}

   void set_covers_dir(std::filesystem::path dir) { covers_dir_ = std::move(dir); }
   const std::filesystem::path &covers_dir() const { return covers_dir_; }

   std::optional<std::filesystem::path> resolve(const GameEntry &game) const;

private:
   std::filesystem::path covers_dir_;
};

// Loads and caches cover textures per renderer. Falls back to SDL's BMP loader
// when SDL3_image is not compiled in. release() must run before the renderer
// is destroyed.
class CoverCache {
public:
   static constexpr size_t kMaxTextures = 128;

   CoverCache() = default;
   ~CoverCache();
   CoverCache(const CoverCache &) = delete;
   CoverCache &operator=(const CoverCache &) = delete;

   SDL_Texture *acquire(SDL_Renderer *renderer, const std::filesystem::path &path);
   void release();

   size_t size() const { return textures_.size(); }
   size_t failed_lookups() const { return failed_.size(); }
   bool image_decoder_available() const;

private:
   SDL_Renderer *renderer_ = nullptr;
   std::unordered_map<std::string, SDL_Texture *> textures_;
   std::unordered_set<std::string> failed_;
};

} // namespace fonetro
