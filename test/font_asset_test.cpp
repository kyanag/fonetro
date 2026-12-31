// T5.3/T5.4: UTF-8 helpers, ImGui CJK font rendering and icon/cover assets.
#include "ui/CoverAssets.hpp"
#include "ui/LibraryUi.hpp"
#include "ui/UiLayer.hpp"
#include "ui/Utf8.hpp"

#include <SDL3/SDL.h>
#include <imgui.h>

#if defined(FONETRO_HAVE_SDL3_IMAGE) && FONETRO_HAVE_SDL3_IMAGE
#include <SDL3_image/SDL_image.h>
#endif

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

using namespace fonetro;
namespace fs = std::filesystem;

namespace {

int g_failures = 0;

void check(bool condition, const std::string &message)
{
   if (!condition) {
      std::cerr << "FAIL: " << message << '\n';
      ++g_failures;
   }
}

fs::path from_utf8(const std::string &text)
{
   return fs::path(std::u8string(reinterpret_cast<const char8_t *>(text.data()), text.size()));
}

std::string to_utf8(const fs::path &path)
{
   const std::u8string u8 = path.u8string();
   return std::string(reinterpret_cast<const char *>(u8.data()), u8.size());
}

void touch(const fs::path &path, const std::string &bytes = "x")
{
   std::error_code ec;
   fs::create_directories(path.parent_path(), ec);
   std::ofstream out(path, std::ios::binary);
   out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
}

struct TempDir {
   fs::path path;
   TempDir()
   {
      const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
      path = fs::temp_directory_path() / ("fonetro_font_asset_" + std::to_string(stamp));
      fs::create_directories(path);
   }
   ~TempDir()
   {
      std::error_code ec;
      fs::remove_all(path, ec);
   }
};

GameEntry make_game(const std::string &id, const std::string &name, const std::string &ext,
                    const std::string &core)
{
   GameEntry game;
   game.id = id;
   game.content_hash = id;
   game.name = name;
   game.extension = ext;
   game.path = "games/" + name + "." + ext;
   game.core_id = core;
   return game;
}

int count_bright_pixels(SDL_Renderer *renderer, int x0, int y0, int x1, int y1)
{
   SDL_Surface *shot = SDL_RenderReadPixels(renderer, nullptr);
   if (shot == nullptr) {
      return -1;
   }
   int count = 0;
   const SDL_PixelFormatDetails *format = SDL_GetPixelFormatDetails(shot->format);
   for (int y = std::max(0, y0); y < std::min(shot->h, y1); ++y) {
      for (int x = std::max(0, x0); x < std::min(shot->w, x1); ++x) {
         const Uint32 pixel =
             static_cast<const Uint32 *>(static_cast<const void *>(
                 static_cast<const Uint8 *>(shot->pixels) + y * shot->pitch))[x];
         Uint8 r = 0, g = 0, b = 0, a = 0;
         SDL_GetRGBA(pixel, format, nullptr, &r, &g, &b, &a);
         if (r > 90 && g > 90 && b > 90) {
            ++count;
         }
      }
   }
   SDL_DestroySurface(shot);
   return count;
}

} // namespace

int main()
{
   std::cout << std::unitbuf;
   // --- UTF-8 helpers -------------------------------------------------------
   const auto cps = utf8::decode("俄罗斯方块");
   check(cps.size() == 5, "utf8 decode counts 5 CJK code points");
   check(utf8::encode(cps) == "俄罗斯方块", "utf8 encode round-trips CJK");
   check(utf8::from_codepoints("俄罗斯方块", 2) == "俄罗", "utf8 prefix by code point");
   check(utf8::count("Tetris俄罗斯") == 9, "utf8 count mixed ASCII/CJK");
   check(utf8::lower_ascii("TeTrIs") == "tetris", "ASCII lower preserves multi-byte sequences");
   check(utf8::ascii_fold("A中B") == "A?B", "ascii_fold maps each non-ASCII code point to ?");

   // --- CoverResolver priority ---------------------------------------------
   TempDir tmp;
   const fs::path covers = tmp.path / "covers";
   const fs::path games_dir = tmp.path / "games";
   fs::create_directories(covers / "embed_mrp");
   fs::create_directories(games_dir);

   GameEntry tetris = make_game("h1", "俄罗斯方块", "mrp", "embed_mrp");
   tetris.path = to_utf8(games_dir / "俄罗斯方块.mrp");
   touch(games_dir / "俄罗斯方块.mrp");
   CoverResolver resolver(covers);
   check(!resolver.resolve(tetris).has_value(), "no cover anywhere -> nullopt");

   touch(games_dir / "俄罗斯方块.png");
   auto found = resolver.resolve(tetris);
   check(found.has_value() && *found == games_dir / "俄罗斯方块.png",
         "sibling cover next to content file");

   touch(covers / "俄罗斯方块.jpg");
   found = resolver.resolve(tetris);
   check(found.has_value() && *found == covers / "俄罗斯方块.jpg",
         "display-name cover in covers dir beats sibling");
   touch(covers / "embed_mrp" / "h1.jpg");
   found = resolver.resolve(tetris);
   check(found.has_value() && *found == covers / "embed_mrp" / "h1.jpg",
         "core/hash cover beats display-name cover");
   touch(covers / "h1.png");
   found = resolver.resolve(tetris);
   check(found.has_value() && *found == covers / "h1.png", "hash cover beats core/hash cover");

   touch(covers / "tetris.png");
   tetris.icon = "cover:tetris";
   found = resolver.resolve(tetris);
   check(found.has_value() && *found == covers / "tetris.png",
         "icon key cover:<key> resolves under covers dir and wins");
   tetris.icon = "cover/plain";
   found = resolver.resolve(tetris);
   check(found.has_value() && *found == covers / "h1.png",
         "missing icon key falls through to lower-priority candidates");
   touch(tmp.path / "explicit.png");
   tetris.icon = to_utf8(tmp.path / "explicit.png");
   found = resolver.resolve(tetris);
   check(found.has_value() && *found == tmp.path / "explicit.png", "direct icon path wins");

   GameEntry snake = make_game("h2", "贪吃蛇", "jar", "sharpme");
   snake.path = to_utf8(tmp.path / "elsewhere" / "贪吃蛇.jar");
   touch(covers / "贪吃蛇.png");
   found = resolver.resolve(snake);
   check(found.has_value() && *found == covers / "贪吃蛇.png", "Chinese name cover resolves");

   GameEntry hostile = make_game("h3", "../escape", "jar", "sharpme");
   hostile.path = to_utf8(tmp.path / "missing" / "x.jar");
   touch(tmp.path / "escape.png");
   check(!resolver.resolve(hostile).has_value(), "path-like name does not escape covers dir");

   // --- Software renderer + headless ImGui layer ----------------------------
   SDL_Surface *surface = SDL_CreateSurface(960, 620, SDL_PIXELFORMAT_XRGB8888);
   SDL_Renderer *renderer = surface != nullptr ? SDL_CreateSoftwareRenderer(surface) : nullptr;
   check(renderer != nullptr, "software SDL renderer created");
   if (renderer != nullptr) {
      UiLayer layer;
      CoverCache cache;
      const bool layer_ok = layer.init_headless(renderer, 960, 620, "", {});
      check(layer_ok, "headless UiLayer initialized");
      const bool font_ok = layer.cjk_font_loaded();
      std::cout << "font backend: "
                << (font_ok ? layer.font_path() : std::string("ImGui default (no CJK font)"))
                << '\n';
      if (font_ok) {
         std::error_code ec;
         check(fs::is_regular_file(from_utf8(layer.font_path()), ec),
               "discovered font file exists");
         ImFont *body = layer.font_body();
         check(body != nullptr, "body font loaded");
         const float one = UiLayer::text_size(body, UiLayer::kBodyPx, "中").x;
         const float two = UiLayer::text_size(body, UiLayer::kBodyPx, "中文").x;
         const float five = UiLayer::text_size(body, UiLayer::kBodyPx, "俄罗斯方块").x;
         check(two >= one * 1.8f, "two CJK glyphs are about twice as wide as one");
         check(five >= one * 4.5f, "five CJK glyphs are about five times as wide as one");
         const std::string short_text =
             UiLayer::ellipsize(body, UiLayer::kBodyPx, "俄罗斯方块贪吃蛇", 90.0f);
         check(!short_text.empty() && short_text != "俄罗斯方块贪吃蛇" &&
                   UiLayer::text_size(body, UiLayer::kBodyPx, short_text).x <= 90.0f,
               "ellipsize shortens CJK text to fit max width");

      }
      // Font candidate ordering: explicit path wins; a bad explicit path falls
      // through to bundled/system candidates; user dirs are searched first.
      {
         const std::string missing = "Z:/definitely/missing/font.ttf";
         const auto bad_list = font_candidates(missing, {});
         check(!bad_list.empty() && bad_list.front() == missing,
               "explicit font path is the first candidate");
         check(std::find(bad_list.begin(), bad_list.end(), layer.font_path()) != bad_list.end(),
               "bad explicit path falls through to discovered bundled/system font");
         const std::string parent = to_utf8(from_utf8(layer.font_path()).parent_path());
         const auto dir_list = font_candidates("", {parent});
         check(!dir_list.empty() &&
                   from_utf8(dir_list.front()).filename() ==
                       from_utf8(layer.font_path()).filename(),
               "extra font directory is searched before bundled/system fonts");
         const auto exact_list = font_candidates(layer.font_path(), {});
         check(!exact_list.empty() && exact_list.front() == layer.font_path(),
               "explicit valid font path keeps priority");
      }
      if (!font_ok) {
         std::cout << "NOTE: no CJK font file found; font pixel assertions use fallback\n";
      }

      // --- CoverCache: BMP always, PNG when SDL3_image is compiled in ------
      const fs::path bmp = tmp.path / "sample.bmp";
      SDL_Surface *art = SDL_CreateSurface(8, 8, SDL_PIXELFORMAT_XRGB8888);
      check(art != nullptr, "test surface created");
      if (art != nullptr) {
         SDL_FillSurfaceRect(art, nullptr, SDL_MapSurfaceRGB(art, 220, 40, 40));
         check(SDL_SaveBMP(art, to_utf8(bmp).c_str()), "BMP cover written");
         SDL_Texture *t1 = cache.acquire(renderer, bmp);
         check(t1 != nullptr, "BMP cover loads into a texture");
         SDL_Texture *t2 = cache.acquire(renderer, bmp);
         check(t1 == t2 && cache.size() == 1, "repeated acquire reuses the cached texture");
         check(cache.acquire(renderer, tmp.path / "missing.png") == nullptr,
               "missing cover returns nullptr");
         check(cache.failed_lookups() == 1, "failed cover lookup is remembered");
#if defined(FONETRO_HAVE_SDL3_IMAGE) && FONETRO_HAVE_SDL3_IMAGE
         check(cache.image_decoder_available(), "SDL3_image decoder reported available");
         const fs::path png = tmp.path / "sample.png";
         check(IMG_SavePNG(art, to_utf8(png).c_str()), "PNG cover written");
         SDL_ClearError();
         SDL_Texture *t3 = cache.acquire(renderer, png);
         check(t3 != nullptr,
               std::string("PNG cover loads through SDL3_image: ") + SDL_GetError());
         check(cache.size() == 2, "PNG and BMP textures are both cached");
#else
         check(!cache.image_decoder_available(), "image decoder unavailable -> BMP only");
#endif
         cache.release();
         check(cache.size() == 0 && cache.failed_lookups() == 0, "release clears cover cache");
         // Real BMP cover for the LibraryUi render below (covers/tetris.png is
         // a text placeholder, not a decodable image).
         std::error_code ignore;
         fs::remove(covers / "tetris.png", ignore);
         check(SDL_SaveBMP(art, to_utf8(covers / "tetris.bmp").c_str()), "tile cover written");
         SDL_DestroySurface(art);
      }

      // --- LibraryUi render with Chinese names + real cover ----------------
      std::vector<GameEntry> library;
      GameEntry covered = make_game("h1", "俄罗斯方块", "mrp", "embed_mrp");
      covered.icon = "cover:tetris";
      library.push_back(covered);
      library.push_back(make_game("h2", "贪吃蛇", "mrp", "embed_mrp"));
      CoreInfo mrp;
      mrp.id = "embed_mrp";
      mrp.display_name = "Embed MRP";
      mrp.supported_extensions = "mrp";
      LibraryUi ui;
      ui.open({mrp}, library);
      SDL_SetRenderDrawColor(renderer, 18, 20, 28, 255);
      SDL_RenderClear(renderer);
      layer.begin_frame();
      ui.render(layer, library, 2, false, to_utf8(tmp.path / "导入目录"), resolver, cache);
      layer.end_frame();
      check(cache.size() >= 1, "library render loaded the resolved cover");
      const int tile_pixels = count_bright_pixels(renderer, 16, 60, 880, 560);
      check(tile_pixels > 50, "library render paints tiles (bright=" +
                                  std::to_string(tile_pixels) + ")");
      // The first tile is the covered game "俄罗斯方块"; its name strip below
      // the cover must contain painted glyph pixels (CJK label).
      const SDL_FRect tile = ui.tile_rect(0);
      check(tile.w > 0.0f && tile.h > 0.0f, "library tile rect recorded");
      const int name_bright = count_bright_pixels(
          renderer, static_cast<int>(tile.x), static_cast<int>(tile.y + tile.h - 26.0f),
          static_cast<int>(tile.x + tile.w), static_cast<int>(tile.y + tile.h));
      check(name_bright > 10, "Chinese game name paints glyph pixels in tile label (bright=" +
                                  std::to_string(name_bright) + ")");

      cache.release();
      layer.shutdown();
      SDL_DestroyRenderer(renderer);
   }
   if (surface != nullptr) {
      SDL_DestroySurface(surface);
   }

   if (g_failures == 0) {
      std::cout << "PASS: UTF-8 helpers, ImGui Chinese font rendering, cover "
                   "resolution/cache and LibraryUi CJK rendering\n";
   }
   return g_failures == 0 ? 0 : 1;
}
