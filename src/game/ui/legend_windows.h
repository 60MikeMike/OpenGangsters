// The Rooftop's legend windows, opened by the 109 / 110 / 114 layer
// toggle 0x754960 at (400,70) and closed by its layer-off:
//  - 109 Lieutenant's Area, factory type 3 (0x700590): the local gang's
//    lieutenants, `"nick" name` rows, "None" when empty. Opens only with a
//    gang+0x108 member. The picked row drives the mask-8 tint.
//  - 110 Controlled Businesses, type 23 (class 0x542E30, strip style 8): the
//    kind list + the 3-slot strip All / Owned / Protected (0x544620). Its
//    pick is v199 / v198 of the 0x20 tint (0x756FE0 L498-545).
//  - 114 Business Types, type 12 (the same class, style 0): the kind list,
//    v199 of the 0x100 tint (L550-602).
// The kind list is every Economics row + the 15 illegal rows, sorted with
// _strcmpi (0x543010). v199 is -1 until a row is picked (0x5445F0).
//
// The lists are the case-9 list box. When the rows pass the
// screen bottom, the placement 0x6FE910 cuts them and turns the scrollbar on;
// the draw 0x4F3010 / 0x6FE6C0 uses Graphics\Arrows.spr fr0 up, fr1 down (fr2
// / fr3 while held, ids 403 / 404) with a track fill (colour 168) and a thumb
// fill (102). A click on an arrow scrolls one row (0x6FF460 reduction: no
// page ids 405 / 406, no thumb drag 407).
//
// Recode reductions: click-to-select, no chrome child widgets (the header
// combo 0x40933B of the kind list is not drawn), the strip's faces sit at
// the client top in frame-width order.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "core/sim/business_rows.h"
#include "game/app_assets.h"
#include "present/views/iso_view.h"

namespace goc::core { class World; }

namespace goc::game {
class WorldQueries;
}

namespace goc::game::ui {

// The case-9 list box geometry + scroll (pure; test-pinned).
struct ScrollList {
    std::vector<std::string> rows;
    int first = 0, sel = -1;
    int x = 0, y = 0, w = 0;        // design px
    int row_h = 9;
    int visible = 0;                // rows shown (0x6FE910)
    bool scrolls = false;           // this[87]
    int arrow_w = 13, arrow_h = 17; // this[85] / this[86]

    // 0x6FE910: cut the rows at the screen bottom, turn the scrollbar on.
    void place(int screen_h);
    int total_h() const { return visible * row_h; }
    // The 0x4F3010 thumb, 8.8 in retail: track = h - 2 arrows, thumb =
    // track * visible / count, offset = track * first / count, snapped to
    // the end when the last row shows.
    void thumb(int& track_h, int& thumb_y, int& thumb_h) const;
    // A press at design (px,py): an arrow scrolls, a row selects.
    bool press(int px, int py);
};

class LegendWindows {
public:
    explicit LegendWindows(const AppAssets& assets) : assets_(assets) {}

    // Open / close with the layer bits. Windows live on the Rooftop only.
    void sync(unsigned layers, const core::World& world, const WorldQueries& wq,
              int local_gang, int screen_h, int S);
    void close_all();

    bool click(float x, float y, int S);
    void draw(present::Framebuffer& fb, int S) const;

    // v199 (0x5445F0): -1 until a row is picked. The 0x20 window wins when
    // both are up (0x756FE0 L77-87).
    int kind_pick() const;
    // v198 (0x544620): 0 All, 1 Owned, 2 Protected.
    int control_mode() const { return control_mode_; }
    // The picked lieutenant (index1, 0 = none): the 0x700B30 follow target.
    std::uint32_t lieutenant() const;

    bool lt_open() const { return lt_open_; }
    bool control_open() const { return control_open_; }
    bool types_open() const { return types_open_; }
    const ScrollList& types_list() const { return types_; }

    // The kind list's rows, sorted (0x543010), + each row's kind index.
    static void build_kind_list(const data::EconomicsTable& t,
                                std::vector<std::string>& names,
                                std::vector<int>& kinds);

private:
    void open_kind_list(ScrollList& l, int y, int screen_h);
    void draw_list(present::Framebuffer& fb, const ScrollList& l, int S) const;

    const AppAssets& assets_;
    bool lt_open_ = false, control_open_ = false, types_open_ = false;
    ScrollList lts_, control_, types_;
    std::vector<std::uint32_t> lt_index1_;
    std::vector<int> kinds_;
    int control_mode_ = 0;
};

}  // namespace goc::game::ui
