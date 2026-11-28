// U9 (.1): Set Up Business's type picker, the second rolodex list of
// the orders panel (panel +13296.. sub-object and +13356.. list fields; open /
// close 0x5424B0, lists 0x541280 -> 0x541400 count / 0x541510 fill, category
// 0x5419F0, rows 0x541FA0, press 0x5423C0, keys / hover 0x5420B0, the pick
// 0x542540 -> 0x541F70 into +12624 / +12628; draw 0x473A70 and hit 0x590D40 on
// the Clipboard's table +5088 records +0 / +6 / +444 / +474 / +488 / +514).
//
// Pure data and the picker's state machine; the gang page lays out, draws and
// presses it, the map page stages the site (setup_site_ok over the phase's
// masks, game/setup_cover.h).
#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include "game/setup_cover.h"

namespace goc::data {
struct EconState;
class EconomicsTable;
}  // namespace goc::data
namespace goc::core {
class World;
}

namespace goc::game::ui::book {

// One row of a list (0x541510's 12-byte entry: the record's name, the type
// index +4, the mode +8 (the order's +68: 3 legal, 6 warehouse, 9 residential,
// 7 charity, 2 illegal) and the record's size class +9 (rec +64; 1 for the
// illegal rows), which picks the site mask in 0x542540).
struct SetupRow {
    std::string name;
    int kind = 0;
    int mode = 3;
    int size = 1;
};

inline constexpr int kSetupCats = 5;          // tabs 792-796 (strip count 5)
inline constexpr int kSetupRows = 11;         // rows 176-186
inline constexpr int kSetupCatId0 = 792;      // the +444 strip's id base
inline constexpr int kSetupUpId = 174, kSetupDownId = 175;
inline constexpr int kSetupRowId0 = 176;

// 0x541400 / 0x541510 for the panel's +12616 (the size cap) and +12620 (the
// illegal list's gate): list 0 the Commercial group, list 1 the Industrial
// group less types 124 and 139 plus the Warehouse group's first row (mode 6,
// kind 0), list 2 the Interactive-residential group (mode 9, kind relative to
// the group), list 3 the Charity group's first row (mode 7, kind 0), list 4
// the 15 illegal types (mode 2) when +12620 is set. A legal row shows when its
// size class is at most the cap.
std::array<std::vector<SetupRow>, kSetupCats> setup_lists(const data::EconState& st,
                                                          const data::EconomicsTable* names,
                                                          int size_cap, bool illegal);

// U12 (.1): +12616 / +12620 are HUD+0x3148 / +0x314C, written once
// per planning-HUD build by 0x5AB220 (0x5AB46D-0x5AB4F4): the size cap 1 / 3
// / 8 / 9 from the non-empty site masks (else 0) and the illegal byte = the
// block-centre mask non-empty (game/setup_cover.h StripCover). They replace
// U9's CHOICE (every size, the illegal list always).

struct SetupPicker {
    bool open = false;                                 // +13356
    int cat = -1;                                      // +13360
    std::array<std::uint8_t, kSetupCats> cat_state{};  // +13364: 0 / 1 lit / 2 off
    std::array<std::vector<SetupRow>, kSetupCats> lists;
    int scroll = 0;                                    // +13436
    int sel = -1;                                      // +13440 (-1: +13452 clear)
    // The staged type (+12624 kind / +12628 mode); kind -1 = none picked.
    int kind = -1;
    int mode = 0;
    int size = 1;
    std::string name;
    // U12: the planning phase's site masks (0x5AB500), copied at the open;
    // 0x542540 commits the staged row's mask from them.
    SetupSites sites;

    const std::vector<SetupRow>& rows() const {
        static const std::vector<SetupRow> kNone;
        return cat >= 0 && cat < kSetupCats ? lists[static_cast<std::size_t>(cat)] : kNone;
    }
};

// 0x5BAE40 / the 0x5B1D70 case 2 open: fill the lists, the tab states
// (0x5419A0: an empty list is 2), the first non-empty tab lit (0x5419F0), the
// view at its top. False when every list is empty (0x5424B0(0): it closes).
// U12: the lists take the phase's cap and illegal byte (0x5B21A2 / 0x5B219C
// read HUD+0x3148 / +0x314C) and the picker keeps the phase's site masks.
bool setup_open(SetupPicker& p, const data::EconState& st, const data::EconomicsTable* names,
                const StripCoverCache& phase);
// 0x5424B0(0) and the card's teardown: the list shut, the staged type gone.
void setup_close(SetupPicker& p);
// 0x5423C0 L28-L34: tab i (792 + i), when it is not the lit one.
void setup_tab(SetupPicker& p, int i);
// 0x5420B0 L60-L78: 174 / 175 page the view by 11, clamped.
void setup_page(SetupPicker& p, int dir);
// The arrows' states (0x541FA0 L45-L52): 2 = off.
inline bool setup_can_up(const SetupPicker& p) { return p.scroll > 0; }
inline bool setup_can_down(const SetupPicker& p) {
    return p.scroll + kSetupRows < static_cast<int>(p.rows().size());
}
// 0x5423C0 L35-L41 -> 0x542540: row i (176 + i) selected, its type staged.
// False when the row is past the list.
bool setup_pick_row(SetupPicker& p, int i);
// An Edit re-open: the booked (mode, kind) selected again (0x5B3440 reads the
// record's +68 / +69 back into +12628 / +12624). False when no row matches.
bool setup_restore(SetupPicker& p, int mode, int kind);

// The staged type's site gate (U12.4 item 4): the cell is in
// the staged row's mask (0x542540 -> 0x5AAE30: the human's own held vacant
// cells, size 1 / 3 / 8 / 9, or the held vacant block centres for an illegal
// row). CHOICE (named, kept from U9): an illegal row also needs the cell's
// land value inside the type's LVMin..LVMax, the settle's placement gate
// (World::install_premises), so the card never
// books a set-up the settle refuses. False with no type staged.
bool setup_site_ok(const core::World& w, const SetupPicker& p, int fc, int fr, int human);
// The card's cost for the staged type at a site (0x5B82F0 L74-L79: the cell's
// vt+212(mode, kind) = Property_QuoteOrderPrice 0x5271C0 -> +12612). The
// mode-2 quote reads its front's land value. Reduction: the types 2 / 3 / 9
// floor at the cell's live value (vt+0xE0(15)) is not applied (no cell value
// getter for a lot). 0 = no quote.
std::int32_t setup_quote(const core::World& w, const SetupPicker& p, int fc, int fr);

// (WATCH-STRIP-B (3).2): the book map's Rooftop hover
// site. 0x542540 sends the map's Rooftop child the pick message {0x2000, ...,
// [10] = the staged row's size class +9} (0x759DA0: mode +528 = 6, +448 = 1,
// +444 = the size). Each update with +448 set runs 0x756790 (0x754E30 L410):
// the pointer's cell (col = (cam x + x) / 20, row = (cam y + y + 3) / 20,
// truncating) arms the 2-px flash rect +320..+332 (map px) when the staged
// type's site test passes there:
//  - size 1: the cell;
//  - size 3: the 3-cell line through a ring side's middle: (2, 1) / (2, 3) of
//    the block across, (1, 2) / (3, 2) down;
//  - size 8 / 9: the block's inner 3x3 (100 bx + 20, 100 by + 20, 60 x 60);
// any other size or a failed test: no rect. The draw 0x756FE0 (L1590-1640)
// adds a second rect 20 px in when +444 == 8 (the ring's centre cell).
// `map_x` / `map_y` are the pointer in map px (the camera added, no +3).
// The site test is 0x401CC1 on the Rooftop's +0x1F8 bitmap, the panel's
// +0x2E08, where 0x542540 copied the staged row's mask (setup_row_mask): no
// land-value test, so an illegal row lights a block centre the card's
// setup_site_ok CHOICE refuses. `w` and `human` are unused (no gang gate).
struct SetupHover {
    bool on = false;
    int x0 = 0, y0 = 0, x1 = 0, y1 = 0;   // map px
    bool inner = false;                   // +444 == 8
};
SetupHover setup_hover(const core::World& w, const SetupPicker& p, int human, int map_x,
                       int map_y);

}  // namespace goc::game::ui::book
