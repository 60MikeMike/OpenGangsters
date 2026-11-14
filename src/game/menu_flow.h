// Shell-menu start routing (recovered from the
// retail dispatcher 0x63C090):
//
//   page 4 (New Game hub) ──Start Game──► pending-start MODE 2
//                                         = new GENERATED-CITY game
//   page 6 (Game Options) ──Scenarios──► page 7 ──Load──► MODE 4 (.dat)
//
// The generated-city start therefore lives on the New Game page's Start Game
// button, and the Scenarios page lists ONLY the authored scenario files
// (retail builds it from Data\Scenario.txt); there is no "new city" row in
// the retail list. Pure helpers so the routing is unit-testable
// (tests/test_menuflow.cpp) without the app shell.
#pragma once

#include <string>
#include <vector>

namespace goc::game {

// The front-end page set (hoisted out of
// app.cpp's run() for the extracted dump drivers).
enum class MenuPage { Main, Scenarios, LoadGame, HallOfFame, NewGame,
                      ChangeDetails, GameOptions, ShortGame,
                      AdvancedOptions, Tutorials, Briefing };

// The pick token start_scene() dispatches as menu mode 2 (generate a fresh
// random city with the New Game page's settings applied).
inline constexpr const char* kGeneratedCityPick = "new:random";

// Scenario-page list rows from the install's .dat stems: authored scenarios
// only — "save:"-tagged stems (retail slot imports listed by the Load Game
// page) and generated-city rows never appear here.
inline std::vector<std::string> scenario_menu_entries(
    const std::vector<std::string>& stems) {
    std::vector<std::string> rows;
    rows.reserve(stems.size());
    for (const std::string& s : stems)
        if (s.rfind("save:", 0) != 0 && s.rfind("new:", 0) != 0)
            rows.push_back(s);
    return rows;
}

// W19-5: what "play this city again" re-boots for a session resumed from a
// save of `scene` - the UNDERLYING city, fresh (retail 0x7047D0 restarts the
// level, never the snapshot): a generated city replays its seed ("New City
// #<seed>" -> "new:<seed>"), anything else is its own pick. Session::
// start_pick's gocsave branch applies the same rule; the cold menu Continue
// had none, so its restart target stayed empty.
inline std::string restart_pick_for_scene(const std::string& scene) {
    return scene.rfind("New City #", 0) == 0 ? "new:" + scene.substr(10) : scene;
}

}  // namespace goc::game
