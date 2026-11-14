#include "game/ui/book/resources_page.h"

#include <cstdint>
#include <string>

#include "core/map/city_grid.h"
#include "core/sim/world.h"
#include "game/sim_commands.h"
#include "game/ui/book/book_faces.h"
#include "game/ui/scaled_blit.h"
#include "game/ui/verb_picker.h"
#include "game/world_queries.h"
#include "platform/vfs/vfs.h"

namespace goc::game::ui::book {

namespace {

using W = core::World;

// A record berth (640 / 800 rung origin; ui::B) + its 640 / 800 frames.
struct Rec {
    B b;
    std::uint16_t f6[3];   // normal, lit, disabled (640)
    std::uint16_t f8[3];   // the 800 set's frames (a few re-authored)
};
struct Box {
    B b;
    short w6, h6, w8, h8;
};

// ---- right page (table +5124 = 0x7A9720; view_rest_layout §0x4772B0) ----
// Weapon Pool: SP_Res1 fr12 plate, the six icons SP_Res fr(37+2k) (+1 lit),
// the give buttons (ids 246+2k), the pool count digits (SP_Res1 d0 fr1).
constexpr B kRWpPlate{397, 51, 503, 64};
constexpr B kRWpIcon[6] = {{404, 58, 514, 77},   {405, 114, 519, 143},
                           {409, 158, 520, 199}, {406, 212, 511, 264},
                           {407, 245, 519, 308}, {408, 292, 517, 367}};
constexpr Rec kRWpGive[6] = {
    {{512, 66, 644, 77}, {31, 32, 33}, {31, 32, 84}},
    {{512, 113, 644, 136}, {31, 32, 33}, {31, 32, 84}},
    {{512, 160, 644, 196}, {31, 32, 33}, {31, 32, 84}},
    {{512, 207, 644, 256}, {31, 32, 33}, {31, 32, 84}},
    {{512, 255, 644, 316}, {31, 32, 33}, {31, 32, 84}},
    {{512, 302, 644, 375}, {31, 32, 33}, {31, 32, 84}}};
constexpr Box kRWpCount[6] = {{{483, 68, 612, 82}, 26, 21, 26, 26},
                              {{483, 115, 612, 142}, 26, 21, 26, 26},
                              {{483, 162, 612, 202}, 26, 21, 26, 26},
                              {{483, 209, 612, 260}, 26, 21, 26, 26},
                              {{483, 257, 612, 321}, 26, 21, 26, 26},
                              {{483, 304, 612, 381}, 26, 21, 26, 26}};
// The section toggle (+242 / +620: 267 "Go to Black Market" / "Go to
// Vehicle Purchase") and the shops' back button (+464 / +682: 268).
constexpr Rec kRShopBtn{{550, 394, 684, 492}, {78, 79, 78}, {78, 79, 78}};
constexpr Rec kRBmBack{{550, 394, 684, 492}, {78, 79, 78}, {78, 79, 78}};
constexpr Rec kRVpBack{{550, 394, 684, 492}, {76, 77, 76}, {76, 77, 76}};
// Vehicle Pool: SP_Res1 fr15, icons fr70/72/74, give 67-69 (246/248/250).
constexpr B kRVhPlate{373, 58, 468, 68};
constexpr B kRVhIcon[3] = {{478, 84, 601, 104}, {475, 162, 598, 202},
                           {477, 239, 603, 304}};
constexpr std::uint16_t kRVhIconFr[3] = {70, 72, 74};
constexpr Rec kRVhGive[3] = {
    {{399, 109, 500, 129}, {67, 68, 69}, {67, 68, 69}},
    {{399, 186, 500, 228}, {67, 68, 69}, {67, 68, 69}},
    {{399, 272, 500, 333}, {67, 68, 69}, {67, 68, 69}}};
constexpr Box kRVhCount[3] = {{{429, 107, 555, 133}, 46, 28, 26, 26},
                              {{429, 184, 555, 232}, 46, 28, 26, 26},
                              {{429, 271, 555, 337}, 46, 28, 26, 26}};
// Black Market: SP_Res1 fr0; the six picks in the 0x4772B0 draw order
// (ids 260, 257, 259, 258, 262, 261) and the id -> kind map of 0x5EAB70
// psL219-242 (257->1, 258->3, 259->2, 260->0, 261->5, 262->4).
constexpr B kRBmPlate{346, 45, 430, 59};
struct Pick {
    int id;
    Rec r;
};
constexpr Pick kRBmPick[6] = {
    {260, {{372, 180, 463, 228}, {22, 23, 24}, {22, 23, 24}}},
    {257, {{366, 68, 456, 86}, {13, 14, 15}, {13, 14, 15}}},
    {259, {{356, 141, 443, 177}, {19, 20, 21}, {19, 20, 21}}},
    {258, {{361, 121, 452, 151}, {16, 17, 18}, {16, 17, 18}}},
    {262, {{519, 182, 648, 230}, {28, 29, 30}, {28, 29, 30}}},
    {261, {{480, 169, 597, 214}, {25, 26, 27}, {25, 26, 27}}}};
constexpr int kBmKind[6] = {1, 3, 2, 0, 5, 4};   // id 257..262 -> kind
// Vehicle Purchase: SP_Res1 fr13; picks 257->0, 258->1, 259->2.
constexpr B kRVpPlate{355, 59, 445, 74};
constexpr Rec kRVpPick[3] = {
    {{381, 67, 480, 83}, {58, 59, 60}, {58, 59, 60}},
    {{377, 230, 470, 296}, {61, 62, 63}, {61, 62, 63}},
    {{366, 321, 459, 404}, {64, 65, 66}, {64, 65, 66}}};
// The price clip (psL101-123): LieutLeft fr97 plate, the inert ± pair (the
// lieutenant / target load 0x5306E0 / 0x5308F0 sets their states +15103 /
// +15104 to 2, nothing re-enables them), the quoted price (rec 0x7A5A92: bank
// 27 MoneyClip fr5 on BOTH rungs, 10x16), the LawyerRight1 bills + the gang
// cash, the accept / reject panel.
constexpr B kRClipPlate{342, 344, 428, 430};
constexpr Rec kRMinus{{342, 403, 428, 504}, {31, 32, 113}, {31, 32, 119}};
constexpr Rec kRPlus{{450, 403, 565, 504}, {33, 34, 116}, {33, 34, 122}};
constexpr Box kRPrice{{365, 404, 456, 506}, 84, 19, 105, 23};
constexpr B kRBills{361, 377, 445, 473};
constexpr Box kRCash{{365, 432, 457, 540}, 85, 21, 105, 28};
constexpr B kRAccPanel{353, 325, 436, 407};
constexpr Rec kRAccept{{353, 330, 450, 415}, {101, 102, 103}, {101, 102, 103}};
constexpr Rec kRReject{{430, 330, 537, 415}, {104, 105, 106}, {104, 105, 106}};

// ---- left page (table +5120 = 0x7A99F0; §0x4766B0 L231-294) -------------
constexpr B kLWpPlate{44, 168, 56, 212};
constexpr B kLWpIcon[6] = {{51, 175, 68, 225},  {53, 231, 72, 291},
                           {57, 275, 73, 347},  {54, 329, 64, 412},
                           {52, 362, 72, 457},  {56, 409, 70, 515}};
constexpr Rec kLWpMove[6] = {
    {{160, 183, 197, 224}, {34, 35, 36}, {34, 35, 84}},
    {{160, 230, 197, 283}, {34, 35, 36}, {34, 35, 84}},
    {{160, 277, 197, 343}, {34, 35, 36}, {34, 35, 84}},
    {{160, 324, 197, 401}, {34, 35, 36}, {34, 35, 84}},
    {{160, 372, 197, 461}, {34, 35, 36}, {34, 35, 84}},
    {{160, 419, 197, 521}, {34, 35, 36}, {34, 35, 84}}};
constexpr Box kLWpCount[6] = {{{131, 185, 165, 230}, 26, 21, 26, 26},
                              {{131, 232, 165, 290}, 26, 21, 26, 26},
                              {{131, 279, 165, 350}, 26, 21, 26, 26},
                              {{131, 326, 165, 408}, 26, 21, 26, 26},
                              {{131, 374, 165, 469}, 26, 21, 26, 26},
                              {{131, 421, 165, 529}, 26, 21, 26, 26}};
constexpr B kLVhPlate{47, 168, 57, 211};
constexpr B kLVhIcon[3] = {{62, 183, 81, 230}, {60, 247, 79, 311},
                           {64, 310, 83, 390}};
constexpr std::uint16_t kLVhIconFr[3] = {49, 51, 53};
constexpr Rec kLVhMove[3] = {
    {{178, 189, 216, 237}, {55, 56, 57}, {55, 56, 57}},
    {{178, 256, 216, 318}, {55, 56, 57}, {55, 56, 57}},
    {{178, 321, 216, 402}, {55, 56, 57}, {55, 56, 57}}};
constexpr Box kLVhCount[3] = {{{148, 183, 186, 241}, 26, 21, 26, 26},
                              {{148, 252, 186, 322}, 26, 21, 26, 26},
                              {{148, 315, 186, 406}, 26, 21, 26, 26}};

// An item of the report column (the 0x7A62AA strip's slots) and a
// roster tab (the 0x7A6120 strip's), the berths spread_chrome / gang_page use.
B rep_item_berth(int i) {
    return B{static_cast<short>(kCatColX + kCatSlotX), kRepItemY6[i],
             static_cast<short>(kBCatCol.x8 + kCatItemX8), kRepItemY8[i]};
}
B roster_item_berth(std::size_t i) {
    return B{kRosterItemX6, kRosterItemY6[i], kRosterItemX8, kRosterItemY8[i]};
}

// A drawn frame's window rect (BookPaint::put_at's arithmetic, hot spot
// included:  the art moved with the retail blit, the hits follow).
WidgetRect frame_rect(const AppAssets& a, const PageSpace& ps,
                      const std::optional<assets::SpriteBank>& lo,
                      std::size_t fr, const B& b) {
    const auto& bank = book_bank(a, ps.hi, lo);
    int w = 0, h = 0, hx = 0, hy = 0;
    if (bank && fr < bank->size()) {
        const assets::Sprite& s = (*bank)[fr];
        w = ps.hi ? static_cast<int>(s.w * ps.s) : ps.W(s.w);
        h = ps.hi ? static_cast<int>(s.h * ps.s) : ps.W(s.h);
        hx = static_cast<int>(s.hotspot_x * ps.s);
        hy = static_cast<int>(s.hotspot_y * ps.s);
    }
    return {ps.BX(b) + hx, ps.BY(b) + hy, w, h};
}
std::size_t rec_fr(const Rec& r, const PageSpace& ps, int state) {
    return ps.hi ? r.f8[state] : r.f6[state];
}
bool in_rect(const WidgetRect& r, float x, float y) {
    return point_in_rect(x, y, r.x, r.y, r.w, r.h);
}
void digits(const BookPaint& p, const std::optional<assets::SpriteBank>& lo,
            std::size_t base, const Box& bx, long long v, bool dollar) {
    const auto& bank = p.bk(lo);
    if (!bank) return;
    const PageSpace& ps = p.ps;
    const int w = ps.hi ? static_cast<int>(bx.w8 * ps.s) : ps.W(bx.w6);
    const int h = ps.hi ? static_cast<int>(bx.h8 * ps.s) : ps.W(bx.h6);
    draw_digits(p.out, *bank, base, ps.BX(bx.b), ps.BY(bx.b), w, h, v,
                dollar, ps.s);
}

bool shop(int section) {
    return section == kResBlackMarket || section == kResVehiclePurchase;
}
bool weapons_up(int section) {
    return section == kResWeaponPool || section == kResBlackMarket;
}

// Fresh section state (0x531030 / 0x5312D0 entry: a pending sale cancels).
void reset_quote(BookState& st) {
    st.res_price = 0;
    st.res_buy = st.res_sell = false;
    st.res_kind = -1;
}

}  // namespace

void ResourcesPage::enter_weapons(BookState& st, BookConfirm& cf) {
    // Already on the spread: only the section switches (re-entering would
    // stash Resources as the restore target).
    if (st.left_mode != BookLeft::Resources ||
        st.right_mode != BookRight::Resources)
        set_pages(st, cf, BookLeft::Resources, BookRight::Resources);
    st.res_section = BookState::kResSectionWeapons;
    st.res_view = kResWeaponPool;
    st.res_target = 0;   // the weapons always arm the selected lieutenant
    reset_quote(st);
}

void ResourcesPage::enter_vehicles(BookState& st, BookConfirm& cf,
                                   int target) {
    if (st.left_mode != BookLeft::Resources ||
        st.right_mode != BookRight::Resources)
        set_pages(st, cf, BookLeft::Resources, BookRight::Resources);
    st.res_section = BookState::kResSectionVehicles;
    st.res_view = kResVehiclePool;
    st.res_target = (target >= 0 && target <= 2) ? target : 0;
    reset_quote(st);
}

std::uint32_t ResourcesPage::target_index1() const {
    const core::World& w = bx_.app.world;
    const BookState& st = bx_.st;
    if (!weapons_up(st.res_view) && st.res_target != 0) {
        const auto& g = w.gangs()[human_gang_slot(w)];
        return st.res_target == 1 ? g.accountant_index1 : g.attorney_index1;
    }
    if (st.roster.empty()) return 0;
    const int sel = st.roster_sel >= 0 &&
                            st.roster_sel < static_cast<int>(st.roster.size())
                        ? st.roster_sel
                        : 0;
    return static_cast<std::uint32_t>(
               st.roster[static_cast<std::size_t>(sel)]) +
           1;
}

void ResourcesPage::run(int cmd, int item) const {
    const std::uint32_t t1 = target_index1();
    if (t1 == 0) {
        bx_.cues.play(UiCue::Invalid);
        return;
    }
    BookState& st = bx_.st;
    SimCommands& sc = bx_.app.cmd;
    const ResourceCmd c{t1 - 1, item, st.res_price};
    CmdResult r;
    switch (cmd) {
        case 27: r = sc.give_weapon(c); break;
        case 28: r = sc.take_weapon(c); break;
        case 29: r = sc.buy_weapon(c); break;
        case 30: r = sc.sell_weapon(c); break;
        case 31: r = sc.give_vehicle(c); break;
        case 32: r = sc.take_vehicle(c); break;
        case 33: r = sc.buy_vehicle(c); break;
        default: r = sc.sell_vehicle(c); break;
    }
    if (!r.ok) {
        bx_.cues.play(UiCue::Invalid);
        if (r.refusal != core::kRefusalNone && bx_.refusal_voice)
            bx_.refusal_voice(r.refusal);
        return;
    }
    bx_.cues.play(UiCue::Click);
    // 0x683B40 / 0x685CC0: the last one sold disables Accept / Reject and
    // clears the price (0x531830).
    const core::World& w = bx_.app.world;
    if ((cmd == 30 && w.res_person_weapons(t1, item) == 0) ||
        (cmd == 34 && w.res_person_vehicles(t1, item) == 0))
        reset_quote(st);
}

void ResourcesPage::layout(const PageSpace& ps, WidgetList& wl) const {
    const core::World& w = bx_.app.world;
    const AppAssets& a = bx_.app.assets;
    BookState& st = bx_.st;
    const std::size_t g = human_gang_slot(w);
    const std::uint32_t t1 = target_index1();
    const int sec = st.res_view;
    const auto add = [&](int id, const Rec& r,
                         const std::optional<assets::SpriteBank>& bank,
                         bool on, std::function<void()> fn) {
        if (!on) return;   // a disabled hit3 takes no press
        wl.add(id, frame_rect(a, ps, bank, rec_fr(r, ps, 0), r.b),
               std::move(fn));
    };
    if (sec == kResWeaponPool) {
        for (int k = 0; k < W::kResKinds; ++k) {
            const bool on = w.res_weapon_pool(g, k) > 0 &&
                            w.res_person_weapons(t1, k) < W::kResCap;
            add(kResGiveId0 + 2 * k, kRWpGive[k], a.mg_spres, on,
                [this, k] { run(27, k); });
        }
    } else if (sec == kResVehiclePool) {
        for (int r = 0; r < W::kResVehicleRows; ++r) {
            const bool on = w.res_vehicle_pool(g, r) > 0 &&
                            w.res_person_vehicles(t1, r) < W::kResCap;
            add(kResGiveId0 + 2 * r, kRVhGive[r], a.mg_spres, on,
                [this, r] { run(31, r); });
        }
    } else if (sec == kResBlackMarket) {
        for (const Pick& pk : kRBmPick) {
            const int kind = kBmKind[pk.id - kResPickId0];
            const bool on = w.res_person_weapons(t1, kind) < W::kResCap;
            add(pk.id, pk.r, a.mg_spres, on, [this, kind] {
                // 0x530E00: price = word 4769+k, the pick lit, buy mode;
                // Accept is off while the price beats the gang cash.
                BookState& s = bx_.st;
                s.res_kind = kind;
                s.res_price = W::res_weapon_price(kind);
                s.res_buy = true;
                s.res_sell = false;
                bx_.cues.play(UiCue::Click);
            });
        }
    } else {
        for (int r = 0; r < W::kResVehicleRows; ++r) {
            const bool on = w.res_person_vehicles(t1, r) < W::kResCap;
            add(kResPickId0 + r, kRVpPick[r], a.mg_spres, on, [this, r] {
                BookState& s = bx_.st;
                s.res_kind = r;
                s.res_price = W::res_vehicle_price(r);
                s.res_buy = true;
                s.res_sell = false;
                bx_.cues.play(UiCue::Click);
            });
        }
    }
    // 267 / 268: the section toggle (0x531170 / 0x5315B0) and the back to
    // the pool (0x531030 / 0x5312D0 — a pending sale is cancelled).
    if (!shop(sec)) {
        add(kResShopId, kRShopBtn, a.mg_spres, true, [this, sec] {
            BookState& s = bx_.st;
            s.res_view =
                sec == kResWeaponPool ? kResBlackMarket : kResVehiclePurchase;
            reset_quote(s);
            bx_.cues.play(UiCue::Click);
        });
    } else {
        add(kResBackId, sec == kResBlackMarket ? kRBmBack : kRVpBack,
            a.mg_spres, true, [this, sec] {
                BookState& s = bx_.st;
                s.res_view = sec == kResBlackMarket ? kResWeaponPool
                                                       : kResVehiclePool;
                reset_quote(s);
                bx_.cues.play(UiCue::Click);
            });
        // The price clip's accept / reject (265 / 266). Accept is off with
        // no quote or while a buy's price beats the cash (0x530E00 /
        // 0x5306E0 psL95-98); Reject clears the quote (0x531830).
        if (st.res_price != 0) {
            const bool acc_on =
                !(st.res_buy && w.gangs()[g].cash < st.res_price) &&
                st.res_kind >= 0;
            add(kResAcceptId, kRAccept, a.mg_ll, acc_on, [this, sec] {
                const BookState& s = bx_.st;
                const bool wpn = sec == kResBlackMarket;
                if (s.res_buy)
                    run(wpn ? 29 : 33, s.res_kind);
                else if (s.res_sell)
                    run(wpn ? 30 : 34, s.res_kind);
            });
            add(kResRejectId, kRReject, a.mg_ll, true, [this] {
                reset_quote(bx_.st);
                bx_.cues.play(UiCue::Click);
            });
        }
    }
    // The left page's Move/Sell column (234+2k): the pool sections return
    // one to the pool (cmd 28 / 32); in a shop section the click does
    // nothing (selling is by dragging, 0x5E9FD0 psL20-75) — no widget.
    if (st.left_mode != BookLeft::Resources || shop(sec)) return;
    if (sec == kResWeaponPool) {
        for (int k = 0; k < W::kResKinds; ++k) {
            const bool on = w.res_person_weapons(t1, k) > 0 &&
                            w.res_weapon_pool(g, k) < W::kResCap;
            add(kResMoveId0 + 2 * k, kLWpMove[k], a.mg_spres, on,
                [this, k] { run(28, k); });
        }
    } else {
        for (int r = 0; r < W::kResVehicleRows; ++r) {
            const bool on = w.res_person_vehicles(t1, r) > 0 &&
                            w.res_vehicle_pool(g, r) < W::kResCap;
            add(kResMoveId0 + 2 * r, kLVhMove[r], a.mg_spres, on,
                [this, r] { run(32, r); });
        }
    }
}

// Rec 0x7A5A92 draws the quote from bank 27 = MoneyClip.spr, fr5+
// on both rungs (31 frames, byte-identical in Interface\640 and \800; the LL1
// run the page used is 14x23 at 800 and differs at 640 on four digits). No
// AppAssets member carries this bank, so the page loads it once on first use.
const std::optional<assets::SpriteBank>& ResourcesPage::money_clip() const {
    if (!money_clip_tried_) {
        money_clip_tried_ = true;
        const AppAssets& a = bx_.app.assets;
        if (a.pal)
            if (const auto path =
                    bx_.app.vfs.resolve("Graphics/Interface/640/MoneyClip.spr"))
                money_clip_ = assets::SpriteBank::load(path->string(), *a.pal);
    }
    return money_clip_;
}

void ResourcesPage::draw(const BookPaint& p) const {
    const core::World& w = bx_.app.world;
    const AppAssets& a = bx_.app.assets;
    const BookState& st = bx_.st;
    const PageSpace& ps = p.ps;
    const std::size_t g = human_gang_slot(w);
    const std::uint32_t t1 = target_index1();
    const int sec = st.res_view;
    // Every piece goes through the retail blit (frame hot spot
    // added): SP fr37 (0,-5), fr31-36 / 55-57 / 67-69 (-1,-1), the bills.
    const auto put = [&](const std::optional<assets::SpriteBank>& b,
                         const Rec& r, int state) {
        p.put_hotB(b, rec_fr(r, ps, state), r.b);
    };
    if (sec == kResWeaponPool) {
        p.put_hotB(a.mg_spres1, 12, kRWpPlate);
        for (int k = 0; k < W::kResKinds; ++k) {
            const int pool = w.res_weapon_pool(g, k);
            const bool full = w.res_person_weapons(t1, k) >= W::kResCap;
            const bool lit = pool != 0 && !full;
            p.put_hotB(a.mg_spres, static_cast<std::size_t>(37 + 2 * k + lit),
                       kRWpIcon[k]);
            put(a.mg_spres, kRWpGive[k], pool > 0 && !full ? 0 : 2);
            digits(p, a.mg_spres1, 1, kRWpCount[k], pool & 0xFF, false);
        }
        put(a.mg_spres, kRShopBtn, 0);
    } else if (sec == kResVehiclePool) {
        p.put_hotB(a.mg_spres1, 15, kRVhPlate);
        for (int r = 0; r < W::kResVehicleRows; ++r) {
            const int pool = w.res_vehicle_pool(g, r);
            const bool full = w.res_person_vehicles(t1, r) >= W::kResCap;
            p.put_hotB(a.mg_spres,
                       static_cast<std::size_t>(kRVhIconFr[r] +
                                                (pool != 0 && !full)),
                       kRVhIcon[r]);
            put(a.mg_spres, kRVhGive[r], pool > 0 && !full ? 0 : 2);
            digits(p, a.mg_spres1, 1, kRVhCount[r], pool & 0xFF, false);
        }
        put(a.mg_spres, kRShopBtn, 0);
    } else if (sec == kResBlackMarket) {
        p.put_hotB(a.mg_spres1, 0, kRBmPlate);
        for (const Pick& pk : kRBmPick) {
            const int kind = kBmKind[pk.id - kResPickId0];
            const int state =
                st.res_buy && st.res_kind == kind ? 1
                : w.res_person_weapons(t1, kind) >= W::kResCap ? 2
                                                               : 0;
            put(a.mg_spres, pk.r, state);
        }
        put(a.mg_spres, kRBmBack, 0);
    } else {
        p.put_hotB(a.mg_spres1, 13, kRVpPlate);
        for (int r = 0; r < W::kResVehicleRows; ++r) {
            const int state =
                st.res_buy && st.res_kind == r ? 1
                : w.res_person_vehicles(t1, r) >= W::kResCap ? 2
                                                             : 0;
            put(a.mg_spres, kRVpPick[r], state);
        }
        put(a.mg_spres, kRVpBack, 0);
    }
    if (!shop(sec) || st.res_price == 0) return;
    // ---- the price clip (psL101-123) ----
    const std::int64_t cash = w.gangs()[g].cash;
    p.put_hotB(a.mg_ll, 97, kRClipPlate);
    put(a.mg_ll, kRMinus, 2);
    put(a.mg_ll, kRPlus, 2);
    digits(p, money_clip(), 5, kRPrice, st.res_price, true);
    p.put_hotB(a.mg_lwr1, 0, kRBills);
    digits(p, a.mg_lwr1, 1, kRCash, cash, true);
    p.put_hotB(a.mg_ll1, 27, kRAccPanel);
    const bool acc_on = !(st.res_buy && cash < st.res_price) &&
                        st.res_kind >= 0;
    put(a.mg_ll, kRAccept, acc_on ? 0 : 2);
    put(a.mg_ll, kRReject, 0);
}

void ResourcesPage::draw_left(const BookPaint& p) const {
    const core::World& w = bx_.app.world;
    const AppAssets& a = bx_.app.assets;
    const BookState& st = bx_.st;
    const PageSpace& ps = p.ps;
    const std::size_t g = human_gang_slot(w);
    const std::uint32_t t1 = target_index1();
    const int sec = st.res_view;
    // The target +15184 (the weapons always arm the selected lieutenant).
    const int target = weapons_up(sec) ? 0 : st.res_target;
    const auto& all = w.entities().all();
    const auto pal = [&](int i) {
        return a.pal ? (*a.pal)[static_cast<std::uint8_t>(i)]
                     : assets::Rgba{0, 0, 0, 255};
    };
    // The time a team has booked this week (0x5FF5E0's dial state, as the gang
    // page reads it).
    const int hgi = human_gang_idx(w);
    const auto dial_state = [&](std::size_t ent) {
        const int used = w.planning() && hgi >= 0
                             ? w.team_time_used(static_cast<std::size_t>(hgi), ent)
                             : 0;
        return static_cast<std::size_t>(card_dial_state(used));
    };
    // 0x4766B0 L70: strip +2026 (0x7A62AA / 0x7AAF9A), LieutLeft fr82
    // with all six items in state 2 = fr47+i. The spine plate and clips (+2074,
    // +2088) go on top: SpreadChrome::draw_spine, the screen's call.
    p.put_hotB(a.mg_ll, kRepBaseFr, kBCatCol);
    for (int i = 0; i < kRepTabs; ++i)
        p.put_hotB(a.mg_ll, static_cast<std::size_t>(47 + i), rep_item_berth(i));
    // Target 0's roster (L170-184): strip +1632, fr63+i on the
    // selected tab, fr71+i on an empty one; the time pies +1648+14i on the
    // occupied ones (LL1 fr66 / fr67 + state).
    if (target == 0) {
        p.put_hotB(a.mg_ll, 30, kBRosterBase);
        for (std::size_t i = 0; i < 8; ++i) {
            const B item = roster_item_berth(i);
            if (i >= st.roster.size()) {
                p.put_hotB(a.mg_ll, 71 + i, item);
                continue;
            }
            if (static_cast<std::uint32_t>(st.roster[i]) + 1 == t1)
                p.put_hotB(a.mg_ll, 63 + i, item);
            const B pie{17, kRosterPieY6[i], 22, kRosterPieY8[i]};
            p.put_hotB(a.mg_ll1, (ps.hi ? 67u : 66u) + dial_state(st.roster[i]),
                       pie);
        }
    }
    // The header card, the records 0x46FD00 shares for target 0
    // (LL1 fr29, +22) and +5096 / +5104 for 1 / 2 (LL1 fr84 / fr85).
    p.put_hotB(a.mg_ll1, target == 0 ? 29u : ps.hi ? 85u : 84u, kBCardPlate);
    if (t1 != 0 && t1 <= all.size()) {
        const std::size_t ei = t1 - 1;
        const core::Entity& e = all[ei];
        const std::uint32_t bias = w.grid() ? w.grid()->appearance_seed() : 0u;
        if (const assets::Sprite* pt = person_portrait(bx_.st, a, e, bias))
            draw_sprite_scaled(p.out, *pt, ps.BX(kBCardPort), ps.BY(kBCardPort),
                               ps.W(kCardPortS), ps.W(kCardPortS));
        p.put_hotB(a.mg_ll1, 1, kBCardSlip);
        // The accountant / lawyer dial stays state 0, as on their own pages
        // (the recode carries neither field).
        p.put_hotB(a.mg_ll1, 30 + (target == 0 ? dial_state(ei) : 0u), kBCardDial);
        // 0x5FF5E0 / psL127-128: the rows read state 2 when pay + 20 < demand
        // (colours 21 / 176 on target 0, 101 / 3 on targets 1 and 2).
        const bool low = e.paid_wage() + 20 < e.wage_demand;
        const assets::Rgba ink =
            target == 0 ? pal(low ? 176 : 21) : pal(low ? 3 : 101);
        std::string first, nick, sur;
        if (bx_.wq.person_triple(e, first, nick, sur)) {
            p.textB(kBCardName[0], first, ink);
            if (!nick.empty()) p.textB(kBCardName[1], "`" + nick + "'", ink);
            p.textB(kBCardName[2], sur, ink);
        }
        // +150 (y 132) "$" demand, +170 (y 146) "$" pay: 0x5FF5E0 L322-325.
        p.put_hotB(a.mg_ll1, 65, kBCardMoneyPlate);
        p.textB(kBCardPay, "$" + std::to_string(e.wage_demand), ink);
        p.textB(kBCardDemand, "$" + std::to_string(e.paid_wage()), ink);
        // The disabled card buttons: state 2 on all of them.
        p.put_hotB(a.mg_ll, 8, kBCardBtn[0]);
        p.put_hotB(a.mg_ll, 11, kBCardBtn[1]);
        int vehicles = 0;
        for (int r = 0; r < W::kResVehicleRows; ++r)
            vehicles += w.res_person_vehicles(t1, r);
        const auto tally = [&](int i, long long v) {
            digits(p, a.mg_ll1, 43, Box{kBCardDigit[i], 18, 13, 18, 13}, v, false);
        };
        if (target == 0) {
            // +15180: the banner is the team name (entity +352), the gang
            // card's rule: a boss's team carries the gang name.
            std::string team;
            if (e.raw_tag != 31) {
                std::string ln = bx_.wq.person_name(e);
                const std::size_t sp = ln.find(' ');
                if (sp != std::string::npos) ln.resize(sp);
                if (!ln.empty()) team = ln + "'s team";
            }
            if (team.empty()) team = w.gangs()[g].name;
            p.textB(kBCardBanner, team, ink);
            p.put_hotB(a.mg_ll, 17, kBCardBtn[2]);
            p.put_hotB(a.mg_ll, 14, kBCardBtn[3]);
            p.put_hotB(a.mg_ll, 20, kBCardBtn[4]);
            p.put_hotB(a.mg_ll, 37, kBTogReports);
            p.put_hotB(a.mg_ll, 40, kBTogOrders);
            // L208-226: the team (+32, the hoods, + 1), the five guns
            // (+0x184..+0x194, not the non-gun kind 5), the vehicles.
            int team_n = 1;
            for (std::size_t i = 0; i < all.size(); ++i)
                if (i != ei && all[i].kind == core::EntityKind::Person &&
                    all[i].alive && all[i].crew_leader_index1 == t1)
                    ++team_n;
            int guns = 0;
            for (int k = 0; k < 5; ++k) guns += w.res_person_weapons(t1, k);
            tally(0, team_n);
            tally(1, guns);
            tally(2, vehicles);
        } else {
            p.put_hotB(a.mg_ll, 20, kBCardBtn[2]);
            if (target == 1) {
                p.put_hotB(a.mg_al, 16, kBCardBtn[3]);   // +246, bank 13
            } else {
                p.put_hotB(a.mg_ll, 37, kBTogReports);   // +308
                p.put_hotB(a.mg_ll, 40, kBTogOrders);    // +322
            }
            // L96 / L140: the one digit: the person holds a car (+0xAC / +0xEC).
            tally(2, e.vehicle_index1 != 0 || vehicles != 0 ? 1 : 0);
        }
    }
    const auto put = [&](const Rec& r, int state) {
        p.put_hotB(a.mg_spres, rec_fr(r, ps, state), r.b);
    };
    if (weapons_up(sec)) {
        p.put_hotB(a.mg_spres1, 12, kLWpPlate);
        for (int k = 0; k < W::kResKinds; ++k) {
            const int held = w.res_person_weapons(t1, k);
            const bool on = held != 0 && w.res_weapon_pool(g, k) < W::kResCap;
            p.put_hotB(a.mg_spres, static_cast<std::size_t>(37 + 2 * k + on),
                       kLWpIcon[k]);
            digits(p, a.mg_spres1, 1, kLWpCount[k], held & 0xFF, false);
            put(kLWpMove[k], on ? 0 : 2);
        }
    } else {
        p.put_hotB(a.mg_spres1, 14, kLVhPlate);
        for (int r = 0; r < W::kResVehicleRows; ++r) {
            const int held = w.res_person_vehicles(t1, r);
            const bool on =
                held != 0 && w.res_vehicle_pool(g, r) < W::kResCap;
            p.put_hotB(a.mg_spres,
                       static_cast<std::size_t>(kLVhIconFr[r] + on), kLVhIcon[r]);
            digits(p, a.mg_spres1, 1, kLVhCount[r], held & 0xFF, false);
            put(kLVhMove[r], on ? 0 : 2);
        }
    }
}

// The registrar: which icon is under (x,y) and may it drag.
int ResourcesPage::drag_source(const PageSpace& ps, float x, float y) const {
    const core::World& w = bx_.app.world;
    const AppAssets& a = bx_.app.assets;
    BookState& st = bx_.st;
    const std::size_t g = human_gang_slot(w);
    const std::uint32_t t1 = target_index1();
    const int sec = st.res_view;
    const auto over = [&](const std::optional<assets::SpriteBank>& b,
                          std::size_t fr, const B& at) {
        return in_rect(frame_rect(a, ps, b, fr, at), x, y);
    };
    // Right page (0x5EAB70).
    if (sec == kResWeaponPool) {
        for (int k = 0; k < W::kResKinds; ++k)
            if (over(a.mg_spres, static_cast<std::size_t>(37 + 2 * k),
                     kRWpIcon[k]) &&
                w.res_weapon_pool(g, k) > 0 &&
                w.res_person_weapons(t1, k) < W::kResCap)
                return kResDragPoolWeapon + k;
    } else if (sec == kResVehiclePool) {
        for (int r = 0; r < W::kResVehicleRows; ++r)
            if (over(a.mg_spres, kRVhIconFr[r], kRVhIcon[r]) &&
                w.res_vehicle_pool(g, r) > 0 &&
                w.res_person_vehicles(t1, r) < W::kResCap)
                return kResDragPoolVehicle + r;
    } else {
        // The shop picks drag only while Accept is up (+15105 != 2).
        const bool acc_on = st.res_price != 0 && st.res_kind >= 0 &&
                            !(st.res_buy && w.gangs()[g].cash < st.res_price);
        if (sec == kResBlackMarket) {
            for (const Pick& pk : kRBmPick)
                if (acc_on && over(a.mg_spres, rec_fr(pk.r, ps, 0), pk.r.b))
                    return kResDragShopWeapon + kBmKind[pk.id - kResPickId0];
        } else {
            for (int r = 0; r < W::kResVehicleRows; ++r)
                if (acc_on &&
                    over(a.mg_spres, rec_fr(kRVpPick[r], ps, 0), kRVpPick[r].b))
                    return kResDragShopVehicle + r;
        }
    }
    // Left page (0x5E9FD0 psL76-190).
    if (st.left_mode != BookLeft::Resources) return 0;
    if (weapons_up(sec)) {
        for (int k = 0; k < W::kResKinds; ++k) {
            if (!over(a.mg_spres, static_cast<std::size_t>(37 + 2 * k),
                      kLWpIcon[k]) ||
                w.res_person_weapons(t1, k) <= 0)
                continue;
            if (sec == kResBlackMarket) {
                // 0x530EC0: the sell quote = the buy word >> 1.
                st.res_kind = k;
                st.res_price = W::res_weapon_price(k) >> 1;
                st.res_sell = true;
                st.res_buy = false;
            } else if (w.res_weapon_pool(g, k) >= W::kResCap) {
                continue;
            }
            return kResDragLeftWeapon + k;
        }
    } else {
        for (int r = 0; r < W::kResVehicleRows; ++r) {
            if (!over(a.mg_spres, kLVhIconFr[r], kLVhIcon[r]) ||
                w.res_person_vehicles(t1, r) <= 0)
                continue;
            if (sec == kResVehiclePurchase) {
                st.res_kind = r;
                st.res_price = W::res_vehicle_price(r) >> 1;
                st.res_sell = true;
                st.res_buy = false;
            } else if (w.res_vehicle_pool(g, r) >= W::kResCap) {
                continue;
            }
            return kResDragLeftVehicle + r;
        }
    }
    return 0;
}

// The drop decoder: the right page (x past the page origin) takes the left
// icons back (28 / 30 / 32 / 34), the left page takes the right icons
// (27 / 29 / 31 / 33).
bool ResourcesPage::drop(int code, const PageSpace& ps, float x,
                         float y) const {
    (void)y;
    const BookState& st = bx_.st;
    const int sec = st.res_view;
    const bool right = x >= static_cast<float>(ps.X(320));
    if (right) {
        if (code >= kResDragLeftWeapon && code < kResDragPoolWeapon &&
            weapons_up(sec)) {
            if (sec == kResWeaponPool)
                run(28, code - kResDragLeftWeapon);
            else
                run(30, st.res_kind);
            return true;
        }
        if (code >= kResDragLeftVehicle && code < kResDragPoolVehicle &&
            !weapons_up(sec)) {
            if (sec == kResVehiclePool)
                run(32, code - kResDragLeftVehicle);
            else
                run(34, st.res_kind);
            return true;
        }
        return false;
    }
    if (st.left_mode != BookLeft::Resources) return false;
    if (code >= kResDragPoolWeapon && code < kResDragShopWeapon) {
        run(27, code - kResDragPoolWeapon);
        return true;
    }
    if (code >= kResDragShopWeapon && code < kResDragLeftVehicle) {
        run(29, st.res_kind);   // the quoted kind at +15144
        return true;
    }
    if (code >= kResDragPoolVehicle && code < kResDragShopVehicle) {
        run(31, code - kResDragPoolVehicle);
        return true;
    }
    if (code >= kResDragShopVehicle && code < kResDragEnd) {
        run(33, st.res_kind);
        return true;
    }
    return false;
}

void ResourcesPage::draw_ghost(const BookPaint& p, const DragPayload& d,
                               float mx, float my) const {
    if (!is_res_drag(d.code)) return;
    // 0x5ED2E0: the ghost is the record's bank at frame fr0 + 1.
    const int c = d.code;
    std::size_t fr = 0;
    if (c < kResDragPoolWeapon)
        fr = static_cast<std::size_t>(37 + 2 * (c - kResDragLeftWeapon) + 1);
    else if (c < kResDragShopWeapon)
        fr = static_cast<std::size_t>(37 + 2 * (c - kResDragPoolWeapon) + 1);
    else if (c < kResDragLeftVehicle) {
        for (const Pick& pk : kRBmPick)
            if (kBmKind[pk.id - kResPickId0] == c - kResDragShopWeapon)
                fr = static_cast<std::size_t>(pk.r.f6[1]);
    } else if (c < kResDragPoolVehicle)
        fr = static_cast<std::size_t>(kLVhIconFr[c - kResDragLeftVehicle] + 1);
    else if (c < kResDragShopVehicle)
        fr = static_cast<std::size_t>(kRVhIconFr[c - kResDragPoolVehicle] + 1);
    else
        fr = static_cast<std::size_t>(kRVpPick[c - kResDragShopVehicle].f6[1]);
    const auto& bank = p.bk(bx_.app.assets.mg_spres);
    if (!bank || fr >= bank->size()) return;
    const assets::Sprite& s = (*bank)[fr];
    if (s.w <= 0 || mx < 0.0f || my < 0.0f) return;
    // The person ghost's berth (spread_chrome: cursor + 6 px).
    const PageSpace& ps = p.ps;
    p.put_at(bx_.app.assets.mg_spres, fr, static_cast<int>(mx) + ps.W(6),
             static_cast<int>(my) + ps.W(6), false);
}

}  // namespace goc::game::ui::book
