#include "CoverAssets.hpp"

#if defined(FONETRO_HAVE_SDL3_IMAGE) && FONETRO_HAVE_SDL3_IMAGE
#include <SDL3_image/SDL_image.h>
#endif

#include <array>

namespace fonetro {

namespace {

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

std::optional<std::filesystem::path> existing_file(const std::filesystem::path &path)
{
   if (path.empty()) {
      return std::nullopt;
   }
   std::error_code ec;
   if (std::filesystem::is_regular_file(path, ec) && !ec) {
      return path;
   }
   return std::nullopt;
}

const std::array<const char *, 9> &extensions()
{
   static const std::array<const char *, 9> exts = {
       ".png", ".PNG", ".jpg", ".JPG", ".jpeg", ".bmp", ".BMP", ".webp", ".WEBP"};
   return exts;
}

bool safe_component(const std::string &value)
{
   return !value.empty() && value != "." && value != ".." &&
          value.find('/') == std::string::npos && value.find('\\') == std::string::npos &&
          value.find(':') == std::string::npos;
}

} // namespace

std::optional<std::filesystem::path> CoverResolver::resolve(const GameEntry &game) const
{
   // 1. Explicit icon field: direct path, then key relative to covers dir.
   if (!game.icon.empty()) {
      if (auto p = existing_file(path_from_utf8(game.icon))) {
         return p;
      }
      std::string key = game.icon;
      for (const char *prefix : {"cover:", "cover/", "cover\\"}) {
         const std::string p(prefix);
         if (key.rfind(p, 0) == 0) {
            key.erase(0, p.size());
            break;
         }
      }
      if (!key.empty() && !covers_dir_.empty()) {
         if (auto p = existing_file(covers_dir_ / path_from_utf8(key))) {
            return p;
         }
         for (const char *ext : extensions()) {
            if (auto p = existing_file(covers_dir_ / path_from_utf8(key + ext))) {
               return p;
            }
         }
         if (safe_component(key)) {
            for (const char *ext : extensions()) {
               if (auto p = existing_file(covers_dir_ / path_from_utf8(key) /
                                          (std::string("cover") + ext))) {
                  return p;
               }
            }
         }
      }
   }

   // 2. Content hash inside covers dir: <hash>.<ext>, <core_id>/<hash>.<ext>.
   if (!covers_dir_.empty()) {
      if (!game.content_hash.empty() && safe_component(game.content_hash)) {
         for (const char *ext : extensions()) {
            if (auto p = existing_file(covers_dir_ / path_from_utf8(game.content_hash + ext))) {
               return p;
            }
         }
         if (!game.core_id.empty() && safe_component(game.core_id)) {
            for (const char *ext : extensions()) {
               if (auto p = existing_file(covers_dir_ / path_from_utf8(game.core_id) /
                                          path_from_utf8(game.content_hash + ext))) {
                  return p;
               }
            }
         }
      }
      // 3. Display name inside covers dir.
      if (safe_component(game.name)) {
         for (const char *ext : extensions()) {
            if (auto p = existing_file(covers_dir_ / path_from_utf8(game.name + ext))) {
               return p;
            }
         }
         if (!game.core_id.empty() && safe_component(game.core_id)) {
            for (const char *ext : extensions()) {
               if (auto p = existing_file(covers_dir_ / path_from_utf8(game.core_id) /
                                          path_from_utf8(game.name + ext))) {
                  return p;
               }
            }
         }
      }
   }

   // 4. Image sitting next to the content file.
   if (!game.path.empty()) {
      const std::filesystem::path content = path_from_utf8(game.path);
      const std::filesystem::path stem = content.parent_path() / content.stem();
      for (const char *ext : extensions()) {
         if (auto p = existing_file(path_from_utf8(path_to_utf8(stem) + ext))) {
            return p;
         }
      }
   }
   return std::nullopt;
}

CoverCache::~CoverCache()
{
   release();
}

bool CoverCache::image_decoder_available() const
{
#if defined(FONETRO_HAVE_SDL3_IMAGE) && FONETRO_HAVE_SDL3_IMAGE
   return true;
#else
   return false;
#endif
}

void CoverCache::release()
{
   for (auto &entry : textures_) {
      if (entry.second != nullptr) {
         SDL_DestroyTexture(entry.second);
      }
   }
   textures_.clear();
   failed_.clear();
   renderer_ = nullptr;
}

SDL_Texture *CoverCache::acquire(SDL_Renderer *renderer, const std::filesystem::path &path)
{
   if (renderer == nullptr || path.empty()) {
      return nullptr;
   }
   if (renderer != renderer_) {
      release();
      renderer_ = renderer;
   }
   const std::string key = path_to_utf8(path.lexically_normal());
   if (failed_.find(key) != failed_.end()) {
      return nullptr;
   }
   if (auto it = textures_.find(key); it != textures_.end()) {
      return it->second;
   }
   if (textures_.size() >= kMaxTextures) {
      for (auto &entry : textures_) {
         if (entry.second != nullptr) {
            SDL_DestroyTexture(entry.second);
         }
      }
      textures_.clear();
   }

   SDL_Texture *texture = nullptr;
#if defined(FONETRO_HAVE_SDL3_IMAGE) && FONETRO_HAVE_SDL3_IMAGE
   texture = IMG_LoadTexture(renderer_, key.c_str());
#else
   SDL_Surface *surface = SDL_LoadBMP(key.c_str());
   if (surface != nullptr) {
      texture = SDL_CreateTextureFromSurface(renderer_, surface);
      SDL_DestroySurface(surface);
   }
#endif
   if (texture == nullptr) {
      failed_.insert(key);
      return nullptr;
   }
   textures_.emplace(key, texture);
   return texture;
}

} // namespace fonetro
