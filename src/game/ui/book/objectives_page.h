// The objectives text — the 0x704E30 port: the victory-type header (the
// exact 0x704E30 strings), the current standings sorted descending (one line per
// gang leader in his gang's colour), then the scenario briefing. :
// retail has no standalone page; this text fills the Objectives popup (rect @436,
// SaveLoadPage::draw_objectives) and draw() is reachable only by the dump path.
// Read-only: no live widgets.
#pragma once

#include <optional>
#include <string>

#include "data/xtx/scenario_manifest.h"
#include "game/ui/book/book_page.h"

namespace goc::game::ui::book {

class ObjectivesPage {
public:
    // `manifest` / `scene_name` = the session's scenario manifest and scene
    // stem (the briefing tail's fallback: the manifest description).
    ObjectivesPage(const BookContext& bx,
                   const std::optional<data::ScenarioManifest>& manifest,
                   const std::string& scene_name)
        : bx_(bx), manifest_(manifest), scene_name_(scene_name) {}

    void layout(const PageSpace& ps, WidgetList& wl) const {
        (void)ps;
        (void)wl;
    }
    void draw(const BookPaint& p) const { draw_at(p, 62, 46, 236); }
    // The 0x704E30 content at a 640-design origin (x0, y0) in a column
    // `wrap_w` wide: the left page (62, 46, 236) or the Objectives
    // popup on the Game Options view (rect @436). Lines past `max_y` are
    // dropped (the popup window's fixed height).
    void draw_at(const BookPaint& p, int x0, int y0, int wrap_w,
                 int max_y = 1 << 20) const;

    // The briefing text the page prints: the scenario's own (city[8630])
    // else the manifest description, with the QA7-05 "XXX" placeholder
    // substituted (a real territory target) or its dead clause excised.
    std::string briefing() const;

private:
    const BookContext& bx_;
    const std::optional<data::ScenarioManifest>& manifest_;
    const std::string& scene_name_;
};

}  // namespace goc::game::ui::book
