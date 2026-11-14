// The retail Resources spread, mode (10,10). Four
// right-page sections gated like the panel bytes of 0x4772B0 — the Weapon
// Pool (+15071), the Black Market (+15072), the Vehicle Pool (+15121) and
// the Vehicle Purchase screen (+15122) — over the left page's target block
// (0x4766B0: the lieutenant's own weapon / vehicle rows). Purchases go into
// the PERSON's counts (Entity::lt_armory / lt_vehicles), the pool rows move
// stock between the gang armory and the person; the eight commands 27-34
// ride SimCommands. The ± pair 263/264 is inert (0x5EA8C0 lights them, no
// release arm); a sale quotes half the buy word (0x530EC0).
#pragma once

#include <cstdint>
#include <optional>

#include "game/ui/book/book_page.h"
#include "game/ui/drag_payload.h"

namespace goc::game::ui::book {

// Retail widget ids (the 0x7A9720 / 0x7A99F0 records).
inline constexpr int kResMoveId0 = 234;    // + 2k left Move/Sell (cap 422/426)
inline constexpr int kResGiveId0 = 246;    // + 2k right give (cap 423/427)
inline constexpr int kResPickId0 = 257;    // .. 262 shop picks
inline constexpr int kResMinusId = 263, kResPlusId = 264;   // inert
inline constexpr int kResAcceptId = 265, kResRejectId = 266;
inline constexpr int kResShopId = 267, kResBackId = 268;

// The right-page sections.
enum ResSection : int {
    kResWeaponPool = 0,
    kResBlackMarket = 1,
    kResVehiclePool = 2,
    kResVehiclePurchase = 3,
};

// Drag payload codes (0x5ED2E0): left weapon icons 7..12,
// pool weapons 13..18, black market 19..24, left vehicles 25..27, pool
// vehicles 28..30, purchase picks 31..33 (code - base = kind / row).
inline constexpr int kResDragLeftWeapon = 7, kResDragPoolWeapon = 13,
                     kResDragShopWeapon = 19, kResDragLeftVehicle = 25,
                     kResDragPoolVehicle = 28, kResDragShopVehicle = 31,
                     kResDragEnd = 34;
inline constexpr bool is_res_drag(int code) {
    return is_resource_drag(code);
}
static_assert(kResDragLeftWeapon == 7 && kResDragEnd == 34);

class ResourcesPage {
public:
    explicit ResourcesPage(const BookContext& bx) : bx_(bx) {}

    // Enter Weapons 0x531030 / Vehicles 0x5312D0: setMode(10,10), a pending
    // sale is cancelled, the pool section is up. `target` = +15184 (0 the
    // selected lieutenant, 1 the accountant, 2 the lawyer).
    static void enter_weapons(BookState& st, BookConfirm& cf);
    static void enter_vehicles(BookState& st, BookConfirm& cf, int target = 0);

    // The section's target person (entity index + 1; 0 = none).
    std::uint32_t target_index1() const;

    // Right-page widgets, then (left page 10) the Move/Sell column.
    void layout(const PageSpace& ps, WidgetList& wl) const;
    void draw(const BookPaint& p) const;        // right page 10
    void draw_left(const BookPaint& p) const;   // left page 10
    // The dragged icon (its record's lit frame) under the cursor.
    void draw_ghost(const BookPaint& p, const DragPayload& d, float mx,
                    float my) const;

    // The drag registrar (0x5ED2E0 via the page tracks): the payload code of
    // the icon under (x,y), 0 = none. A left-icon drag in a shop section
    // quotes the sell price (0x530EC0) as a side effect.
    int drag_source(const PageSpace& ps, float x, float y) const;
    // The drop decoder (0x5EAB70 / 0x5E9FD0): true when a command ran.
    bool drop(int code, const PageSpace& ps, float x, float y) const;

private:
    void run(int cmd, int item) const;   // emit cmd 27..34 + the refresh
    // The quoted price's bank (rec 0x7A5A92), loaded on first use.
    const std::optional<assets::SpriteBank>& money_clip() const;
    const BookContext& bx_;
    mutable std::optional<assets::SpriteBank> money_clip_;
    mutable bool money_clip_tried_ = false;
};

}  // namespace goc::game::ui::book
