// T5.2/T5.4 library shell: pure model checks + headless Dear ImGui interaction
// (mouse clicks, keyboard activation, UTF-8 search, settings actions).
#include "ui/CoverAssets.hpp"
#include "ui/KeypadUi.hpp"
#include "ui/LibraryUi.hpp"
#include "ui/OverlayMenu.hpp"
#include "ui/UiLayer.hpp"

#include <SDL3/SDL.h>
#include <imgui.h>

#include <algorithm>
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

struct Rig {
   SDL_Surface *surface = nullptr;
   SDL_Renderer *renderer = nullptr;
   UiLayer layer;
   CoverResolver resolver;
   CoverCache cache;

   bool init(int w = 960, int h = 640)
   {
      surface = SDL_CreateSurface(w, h, SDL_PIXELFORMAT_XRGB8888);
      if (surface == nullptr) return false;
      renderer = SDL_CreateSoftwareRenderer(surface);
      if (renderer == nullptr) return false;
      return layer.init_headless(renderer, w, h, "", {});
   }
   void shutdown()
   {
      cache.release();
      layer.shutdown();
      if (renderer != nullptr) SDL_DestroyRenderer(renderer);
      if (surface != nullptr) SDL_DestroySurface(surface);
      renderer = nullptr;
      surface = nullptr;
   }
};

LibraryAction frame(Rig &rig, LibraryUi &ui, const std::vector<GameEntry> &games,
                    SafeInsets safe = {})
{
   rig.layer.begin_frame();
   LibraryAction action = ui.render(rig.layer, games, 2, false, "build/imports", rig.resolver,
                                    rig.cache, safe);
   rig.layer.end_frame();
   return action;
}

LibraryAction click(Rig &rig, LibraryUi &ui, const std::vector<GameEntry> &games, float x, float y)
{
   ImGuiIO &io = ImGui::GetIO();
   io.AddMousePosEvent(x, y);
   io.AddMouseButtonEvent(0, true);
   frame(rig, ui, games);
   io.AddMouseButtonEvent(0, false);
   return frame(rig, ui, games);
}

// Mirrors the host event loop: keep rendering while ImGui still has trickled
// input events waiting for a later frame.
LibraryAction settle(Rig &rig, LibraryUi &ui, const std::vector<GameEntry> &games,
                     int max_frames = 16)
{
   LibraryAction action;
   int frames = 0;
   do {
      action = frame(rig, ui, games);
      ++frames;
   } while (rig.layer.has_pending_input() && frames < max_frames);
   return action;
}

LibraryAction press_key(Rig &rig, LibraryUi &ui, const std::vector<GameEntry> &games,
                        ImGuiKey key)
{
   ImGuiIO &io = ImGui::GetIO();
   io.AddKeyEvent(key, true);
   LibraryAction action = frame(rig, ui, games);
   io.AddKeyEvent(key, false);
   frame(rig, ui, games);
   return action;
}

} // namespace

int main()
{
   CoreInfo mrp;
   mrp.id = "embed_mrp";
   mrp.display_name = "Embed MRP";
   mrp.supported_extensions = "mrp";
   CoreInfo j2me;
   j2me.id = "sharpme";
   j2me.display_name = "SharpME";
   j2me.supported_extensions = "jar|jad";
   CoreInfo bare;
   bare.id = "gbcore";
   bare.display_name = "Game Boy";
   CoreInfo dotted;
   dotted.id = "x";
   dotted.supported_extensions = " .GBC | gb";

   // Tabs are derived generically from the discovered cores, not hard-coded.
   check(LibraryUi::tab_label_for_core(mrp) == "MRP", "mrp core tab label");
   check(LibraryUi::tab_label_for_core(j2me) == "JAR", "jar|jad core tab label is first ext");
   check(LibraryUi::tab_label_for_core(bare) == "GAME BOY", "empty extensions fall back to name");
   check(LibraryUi::tab_label_for_core(dotted) == "GBC", "tab label strips dot/space and uppercases");

   std::vector<GameEntry> games;
   games.push_back(make_game("t", "Tetris", "mrp", "embed_mrp"));
   games.push_back(make_game("s", "Snake", "jar", "sharpme"));
   games.push_back(make_game("o", "OldPhone", "jad", "sharpme"));
   games.push_back(make_game("g", "Ghost", "gb", "removed_core"));
   games.push_back(make_game("d", "Demo2", "mrp", "embed_mrp"));

   // --- Pure model ----------------------------------------------------------
   LibraryUi ui;
   ui.open({mrp, j2me}, games);
   check(ui.tab_count() == 4, "two core tabs + OTHER + SETTINGS");
   check(ui.active_tab_label() == "MRP", "first core tab active by default");
   auto visible = ui.visible_games(games);
   check(visible.size() == 2 && visible[0] == 0 && visible[1] == 4,
         "MRP tab filters games by bound core");
   check(ui.selected_game(games) == 0, "first tile selected by default");

   ui.select_tab(1, games);
   check(ui.active_tab_label() == "JAR", "select_tab switches to JAR");
   visible = ui.visible_games(games);
   check(visible.size() == 2 && visible[0] == 1 && visible[1] == 2,
         "JAR tab groups .jar and .jad games");
   ui.select_tab(2, games);
   check(ui.active_tab_label() == "OTHER", "unresolved core entries get OTHER tab");
   visible = ui.visible_games(games);
   check(visible.size() == 1 && visible[0] == 3, "OTHER tab lists detached entries");
   ui.select_tab(3, games);
   check(ui.active_tab_label() == "SETTINGS" && ui.settings_active(),
         "SETTINGS tab is the last tab");

   LibraryUi direct;
   direct.open({mrp, j2me}, games, "sharpme");
   check(direct.active_tab_label() == "JAR" && !direct.settings_active(),
         "open() honors initial core tab");

   LibraryUi empty;
   empty.open({mrp, j2me}, {});
   check(empty.visible_games({}).empty() && empty.selected_game({}) == -1,
         "empty library has no selected game");

   // --- Headless ImGui interaction -----------------------------------------
   Rig rig;
   const bool rig_ok = rig.init();
   check(rig_ok, "headless ImGui rig initialized (software renderer)");
   if (rig_ok) {
      LibraryUi gui;
      gui.open({mrp, j2me}, games);
      LibraryAction action = frame(rig, gui, games);
      check(action.type == LibraryAction::Type::None, "first frame has no action");
      check(gui.layout().tab_rects.size() == 4, "four tab hit-rects laid out");
      const SDL_FRect jar_tab = gui.layout().tab_rects[1];
      action = click(rig, gui, games, jar_tab.x + jar_tab.w * 0.5f, jar_tab.y + jar_tab.h * 0.5f);
      check(gui.active_tab_label() == "JAR", "clicking JAR tab switches tab");
      check(action.type == LibraryAction::Type::None, "tab click does not launch");

      SDL_FRect tile = gui.tile_rect(0);
      check(tile.w > 0.0f && tile.h > 0.0f, "tile hit-rect recorded");
      action = click(rig, gui, games, tile.x + tile.w * 0.5f, tile.y + tile.h * 0.5f);
      check(action.type == LibraryAction::Type::Launch && action.game_index == 1,
            "clicking first JAR tile launches Snake");

      tile = gui.tile_rect(2); // two JAR games + ADD GAME tile
      action = click(rig, gui, games, tile.x + tile.w * 0.5f, tile.y + tile.h * 0.5f);
      check(action.type == LibraryAction::Type::Rescan, "clicking ADD GAME tile rescans");

      const SDL_FRect mrp_tab = gui.layout().tab_rects[0];
      click(rig, gui, games, mrp_tab.x + mrp_tab.w * 0.5f, mrp_tab.y + mrp_tab.h * 0.5f);
      check(gui.active_tab_label() == "MRP", "clicking MRP tab switches back");
      tile = gui.tile_rect(1); // second MRP game = Demo2 (index 4)
      action = click(rig, gui, games, tile.x + tile.w * 0.5f, tile.y + tile.h * 0.5f);
      check(action.type == LibraryAction::Type::Launch && action.game_index == 4,
            "clicking second MRP tile launches Demo2");

      // Fast taps arriving as one event batch (down+up before any frame, as SDL
      // often delivers while the library screen is event-driven). ImGui trickles
      // these across frames; rendering only until pending input is drained makes
      // one tap switch the tab and prevents stale releases drifting to old tabs.
      {
         ImGuiIO &io = ImGui::GetIO();
         const SDL_FRect jar_tab = gui.layout().tab_rects[1];
         io.AddMouseSourceEvent(ImGuiMouseSource_Mouse);
         io.AddMousePosEvent(jar_tab.x + jar_tab.w * 0.5f, jar_tab.y + jar_tab.h * 0.5f);
         io.AddMouseButtonEvent(0, true);
         io.AddMouseButtonEvent(0, false);
         settle(rig, gui, games);
         check(gui.active_tab_label() == "JAR",
               "single fast click switches tab (got '" + gui.active_tab_label() + "')");
         check(!rig.layer.has_pending_input(), "input queue drained after fast click");

         // Touchscreen-style tap: position, down, position, up in one batch.
         const SDL_FRect mrp_tab = gui.layout().tab_rects[0];
         const float mx = mrp_tab.x + mrp_tab.w * 0.5f;
         const float my = mrp_tab.y + mrp_tab.h * 0.5f;
         io.AddMouseSourceEvent(ImGuiMouseSource_TouchScreen);
         io.AddMousePosEvent(mx, my);
         io.AddMouseButtonEvent(0, true);
         io.AddMousePosEvent(mx, my);
         io.AddMouseButtonEvent(0, false);
         settle(rig, gui, games);
         check(gui.active_tab_label() == "MRP", "touch-style fast tap switches tab");
         check(!rig.layer.has_pending_input(), "touch input queue drained");

         // A following tap must land on the tapped tab, not drift to a neighbour
         // through a stale release left over from the previous tap.
         const SDL_FRect settings_tab = gui.layout().tab_rects[3];
         io.AddMouseSourceEvent(ImGuiMouseSource_Mouse);
         io.AddMousePosEvent(settings_tab.x + settings_tab.w * 0.5f,
                             settings_tab.y + settings_tab.h * 0.5f);
         io.AddMouseButtonEvent(0, true);
         io.AddMouseButtonEvent(0, false);
         settle(rig, gui, games);
         check(gui.active_tab_label() == "SETTINGS" && gui.settings_active(),
               "tap after tab switch lands on the tapped tab (got '" +
                   gui.active_tab_label() + "')");
      }
      gui.select_tab(0, games);
      frame(rig, gui, games);

      // Search field: click, type ASCII, filter live, Enter launches first hit.
      const SDL_FRect search = gui.layout().search_rect;
      click(rig, gui, games, search.x + search.w * 0.5f, search.y + search.h * 0.5f);
      check(gui.search_focused(), "clicking search bar focuses it");
      ImGui::GetIO().AddInputCharactersUTF8("DEMO");
      frame(rig, gui, games);
      check(gui.search_query() == "DEMO", "text input appends to query");
      check(gui.visible_games(games).size() == 1 && gui.visible_games(games)[0] == 4,
            "search is case-insensitive");
      action = press_key(rig, gui, games, ImGuiKey_Enter);
      check(action.type == LibraryAction::Type::Launch && action.game_index == 4,
            "Enter in search launches first match");
      // EnterReturnsTrue deactivates the field (in the app it launches); click
      // the search bar again before editing further.
      // Click near the start of the text field (not the same point as the first
      // click, which would register as a double-click and select the word).
      click(rig, gui, games, search.x + 140.0f, search.y + search.h * 0.5f);
      check(gui.search_focused(), "search refocuses after Enter");
      press_key(rig, gui, games, ImGuiKey_Backspace);
      check(gui.search_query() == "DEM",
            "backspace edits query (got '" + gui.search_query() + "')");
      press_key(rig, gui, games, ImGuiKey_Escape);
      check(gui.search_query().empty(),
            "Esc clears query first (got '" + gui.search_query() + "')");
      check(gui.search_focused(), "search stays focused after clearing");
      press_key(rig, gui, games, ImGuiKey_Escape);
      check(!gui.search_focused(), "second Esc leaves search");
      ImGui::GetIO().AddInputCharactersUTF8("ignored");
      frame(rig, gui, games);
      check(gui.search_query().empty(), "text ignored while not in search");

      // Slash focuses search; Chinese query filters by real UTF-8 name.
      std::vector<GameEntry> cjk_games = games;
      cjk_games.push_back(make_game("c", "俄罗斯方块", "mrp", "embed_mrp"));
      LibraryUi zh;
      zh.open({mrp, j2me}, cjk_games);
      frame(rig, zh, cjk_games);
      press_key(rig, zh, cjk_games, ImGuiKey_Slash);
      check(zh.search_focused(), "slash focuses search");
      ImGui::GetIO().AddInputCharactersUTF8("俄罗");
      frame(rig, zh, cjk_games);
      check(zh.search_query() == "俄罗", "UTF-8 characters stored intact");
      visible = zh.visible_games(cjk_games);
      check(visible.size() == 1 && cjk_games[visible[0]].name == "俄罗斯方块",
            "Chinese query filters library by real UTF-8 name");
      press_key(rig, zh, cjk_games, ImGuiKey_Backspace);
      check(zh.search_query() == "俄", "backspace removes one whole CJK code point");
      check(zh.visible_games(cjk_games).size() == 1, "single CJK character still matches");
      ImGui::GetIO().AddInputCharactersUTF8("贪");
      frame(rig, zh, cjk_games);
      check(zh.search_query() == "俄贪" && zh.visible_games(cjk_games).empty(),
            "multi-character CJK query yields no false match");
      action = press_key(rig, zh, cjk_games, ImGuiKey_Enter);
      check(action.type == LibraryAction::Type::None, "Enter with no results does nothing");
      press_key(rig, zh, cjk_games, ImGuiKey_Escape); // clear
      press_key(rig, zh, cjk_games, ImGuiKey_Escape); // leave search

      // SETTINGS tab actions via clicks and keyboard.
      gui.select_tab(3, games);
      frame(rig, gui, games);
      check(gui.settings_active(), "SETTINGS active for action test");
      const SDL_FRect &sa = gui.layout().settings_area;
      const float row_h = gui.layout().settings_row_h;
      auto click_row = [&](size_t row) {
         return click(rig, gui, games, sa.x + 40.0f, sa.y + row_h * static_cast<float>(row) + 18.0f);
      };
      action = click_row(0);
      check(action.type == LibraryAction::Type::ScaleCycle, "setting row 0 cycles game scale");
      action = click_row(1);
      check(action.type == LibraryAction::Type::FullscreenToggle,
            "setting row 1 toggles fullscreen");
      action = click_row(2);
      check(action.type == LibraryAction::Type::Rescan, "setting row 2 rescans");
      action = click_row(3);
      check(action.type == LibraryAction::Type::Exit, "setting row 3 exits");

      // F5 exits from the library.
      action = press_key(rig, gui, games, ImGuiKey_F5);
      check(action.type == LibraryAction::Type::Exit, "F5 exits from library");

      // Empty library: the ADD GAME tile is clickable and rescans.
      LibraryUi gui_empty;
      gui_empty.open({mrp, j2me}, {});
      frame(rig, gui_empty, {});
      check(gui_empty.layout().empty_state, "empty library reports empty state");
      const SDL_FRect add = gui_empty.layout().empty_tile_rect;
      check(add.w > 0.0f && add.h > 0.0f, "empty ADD GAME tile laid out");
      action = click(rig, gui_empty, {}, add.x + add.w * 0.5f, add.y + add.h * 0.5f);
      check(action.type == LibraryAction::Type::Rescan, "clicking empty ADD GAME rescans");

      // --- In-game overlay menu (ImGui) -------------------------------------
      OverlayMenu menu;
      menu.open(MenuScreen::InGame, {{"Resume game", "resume"}, {"Save State", "save_state"},
                                     {"Exit Fonetro", "exit_app"}});
      ImGuiIO &io = ImGui::GetIO();
      auto menu_frame = [&]() {
         rig.layer.begin_frame();
         std::string id = menu.render(rig.layer, 960, 640);
         rig.layer.end_frame();
         return id;
      };
      menu_frame();
      io.AddKeyEvent(ImGuiKey_DownArrow, true);
      menu_frame();
      io.AddKeyEvent(ImGuiKey_DownArrow, false);
      menu_frame();
      check(menu.selected() == 1, "Down arrow moves overlay menu selection");
      io.AddKeyEvent(ImGuiKey_DownArrow, true);
      menu_frame();
      io.AddKeyEvent(ImGuiKey_DownArrow, false);
      menu_frame();
      io.AddKeyEvent(ImGuiKey_UpArrow, true);
      menu_frame();
      io.AddKeyEvent(ImGuiKey_UpArrow, false);
      menu_frame();
      check(menu.selected() == 1, "Up arrow moves selection back");
      io.AddKeyEvent(ImGuiKey_Enter, true);
      const std::string activated = menu_frame();
      io.AddKeyEvent(ImGuiKey_Enter, false);
      menu_frame();
      check(activated == "save_state", "Enter activates overlay menu row (got '" + activated + "')");
      check(menu.selected_id() == "save_state", "selected_id tracks menu selection");
      menu.close();
      check(!menu.visible(), "close hides overlay menu");

      // Overlay menu accepts the same safe-area insets as the library shell.
      menu.open(MenuScreen::InGame, {{"Resume game", "resume"}});
      rig.layer.begin_frame();
      menu.render(rig.layer, 960, 640, SafeInsets{24.0f, 36.0f, 44.0f, 60.0f});
      rig.layer.end_frame();
      menu.close();

      // --- Android edge-to-edge safe area -----------------------------------
      // Status bar / cutout at the top and navigation bar at the bottom must not
      // cover interactive content: tabs start below the top inset and the
      // status/search bars end above the bottom inset.
      LibraryUi safe_ui;
      safe_ui.open({mrp, j2me}, games);
      const SafeInsets insets{24.0f, 36.0f, 44.0f, 60.0f};
      frame(rig, safe_ui, games, insets);
      bool tabs_inside = !safe_ui.layout().tab_rects.empty();
      for (const SDL_FRect &r : safe_ui.layout().tab_rects) {
         tabs_inside = tabs_inside && r.x >= insets.left && r.y >= insets.top &&
                       r.x + r.w <= 960.0f - insets.right;
      }
      check(tabs_inside, "safe insets keep the tab bar clear of the status bar/cutout");
      const SDL_FRect safe_status = safe_ui.layout().status_area;
      const SDL_FRect safe_search = safe_ui.layout().search_rect;
      check(safe_search.y + safe_search.h <= 640.0f - insets.bottom &&
                safe_status.y >= insets.top,
            "safe insets keep bottom bars above the navigation bar");
      check(safe_search.x >= insets.left &&
                safe_search.x + safe_search.w <= 960.0f - insets.right,
            "safe insets keep content out of left/right cutouts");

      // --- Virtual keypad hit targets (ImGui press/release edges) -----------
      const KeypadLayout keypad = make_keypad_layout("classic", false);
      const SDL_FRect keypad_area{0.0f, 300.0f, 300.0f, 320.0f};
      auto keypad_frame = [&](const std::optional<VirtualKey> &active) {
         rig.layer.begin_frame();
         KeypadInteraction ki =
             render_keypad(rig.layer, keypad_area, keypad, KeypadMode::Keyboard, active);
         rig.layer.end_frame();
         return ki;
      };
      keypad_frame(std::nullopt); // layout warm-up
      const KeyRect &first_key = keypad.keys.front();
      const float kx = keypad_area.x + (first_key.x + first_key.w * 0.5f) * keypad_area.w;
      const float ky = keypad_area.y + (first_key.y + first_key.h * 0.5f) * keypad_area.h;

      // Physical-key feedback: highlight_mask repaints that key without any
      // mouse/key event and without changing the emitted press/release edges.
      auto sample_pixel = [&](float x, float y, Uint8 &r, Uint8 &g, Uint8 &b) {
         SDL_Surface *shot = SDL_RenderReadPixels(rig.renderer, nullptr);
         if (shot == nullptr) return;
         const float px = x * static_cast<float>(shot->w) / 960.0f;
         const float py = y * static_cast<float>(shot->h) / 640.0f;
         const int ix = std::clamp(static_cast<int>(px), 0, shot->w - 1);
         const int iy = std::clamp(static_cast<int>(py), 0, shot->h - 1);
         const Uint32 pixel =
             static_cast<const Uint32 *>(static_cast<const void *>(
                 static_cast<const Uint8 *>(shot->pixels) + iy * shot->pitch))[ix];
         Uint8 alpha = 0;
         SDL_GetRGBA(pixel, SDL_GetPixelFormatDetails(shot->format), nullptr, &r, &g, &b,
                     &alpha);
         SDL_DestroySurface(shot);
      };
      const float key_px =
          keypad_area.x + first_key.x * keypad_area.w + 10.0f;
      const float key_py =
          keypad_area.y + first_key.y * keypad_area.h + 10.0f;
      Uint8 r0 = 0, g0 = 0, b0 = 0;
      keypad_frame(std::nullopt);
      sample_pixel(key_px, key_py, r0, g0, b0);
      rig.layer.begin_frame();
      const KeypadInteraction highlight_ki = render_keypad(
          rig.layer, keypad_area, keypad, KeypadMode::Keyboard, std::nullopt,
          virtual_key_bit(first_key.key));
      rig.layer.end_frame();
      check(!highlight_ki.pressed.has_value() && !highlight_ki.released.has_value(),
            "highlight mask alone emits no press/release edge");
      Uint8 r1 = 0, g1 = 0, b1 = 0;
      sample_pixel(key_px, key_py, r1, g1, b1);
      check(b1 > b0 + 60 && r1 > r0 + 20,
            "highlight_mask repaints the virtual key as pressed (physical input feedback)");
      keypad_frame(std::nullopt); // clear highlight before the click test
      io.AddMousePosEvent(kx, ky);
      io.AddMouseButtonEvent(0, true);
      KeypadInteraction ki = keypad_frame(std::nullopt);
      check(ki.pressed.has_value() && *ki.pressed == first_key.key,
            "mouse down on keypad key reports press");
      io.AddMouseButtonEvent(0, false);
      ki = keypad_frame(first_key.key);
      check(ki.released.has_value() && *ki.released == first_key.key,
            "mouse up on keypad key reports release");
      // Non-interactive keypad (paused/menu) must not emit edges.
      io.AddMousePosEvent(kx, ky);
      io.AddMouseButtonEvent(0, true);
      rig.layer.begin_frame();
      ki = render_keypad(rig.layer, keypad_area, keypad, KeypadMode::Keyboard, std::nullopt, 0u,
                         false);
      rig.layer.end_frame();
      check(!ki.pressed.has_value(), "non-interactive keypad ignores presses");
      io.AddMouseButtonEvent(0, false);
      rig.layer.begin_frame();
      render_keypad(rig.layer, keypad_area, keypad, KeypadMode::Keyboard, std::nullopt, 0u, false);
      rig.layer.end_frame();

      rig.shutdown();
   }

   if (g_failures == 0) {
      std::cout << "PASS: library UI model + ImGui clicks/keys/Chinese search/settings/empty "
                   "state\n";
   }
   return g_failures == 0 ? 0 : 1;
}
