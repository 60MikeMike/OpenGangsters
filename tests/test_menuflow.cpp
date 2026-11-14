// R2 — shell-menu start routing (game/menu_flow.h against
// The dispatcher-recovered page graph):
//   New Game "Start Game" -> pending-start mode 2 = generated city DIRECTLY;
//   Scenarios page (via Game Options) lists ONLY the authored .dat stems.
#include <string>
#include <vector>

#include "game/menu_flow.h"
#include "test_framework.h"

using goc::game::kGeneratedCityPick;
using goc::game::scenario_menu_entries;

// The Start Game pick is the mode-2 token: start_scene() dispatches every
// "new:"-prefixed pick through the procedural-city generator (menu mode 2).
GOC_TEST(menuflow_start_game_is_generated_city) {
    const std::string pick = kGeneratedCityPick;
    EXPECT_EQ(pick.rfind("new:", 0), 0u);
}

// Scenario rows: authored stems only, order preserved; retail-slot imports
// ("save:" rows belong to the Load Game page) and any generated-city token
// never reach the list (retail page 7 = Data\Scenario.txt entries).
GOC_TEST(menuflow_scenario_list_authored_only) {
    const std::vector<std::string> stems = {
        "Scene1", "save:Week 1.011", "Scene2", "new:random", "Scene10"};
    const std::vector<std::string> rows = scenario_menu_entries(stems);
    EXPECT_EQ(rows.size(), 3u);
    if (rows.size() == 3) {
        EXPECT_EQ(rows[0], std::string("Scene1"));
        EXPECT_EQ(rows[1], std::string("Scene2"));
        EXPECT_EQ(rows[2], std::string("Scene10"));
    }
    for (const std::string& r : rows) {
        EXPECT(r.rfind("new:", 0) != 0);
        EXPECT(r.rfind("save:", 0) != 0);
    }
}

// Empty install dir -> empty list (the page renders with Load disabled).
GOC_TEST(menuflow_scenario_list_empty_ok) {
    EXPECT(scenario_menu_entries({}).empty());
}
