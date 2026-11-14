#include "game/ui/book/ledger_page.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <string>

#include "core/sim/world.h"
#include "game/cell_info.h"
#include "game/pixel_font.h"
#include "game/sim_commands.h"
#include "game/world_queries.h"

namespace goc::game::ui::book {

using assets::Rgba;

namespace {
// 0x51FA90: the Risk row's words, index = World::gang_risk_level.
const char* ledger_risk_word(int lvl) {
    static constexpr const char* kWords[5] = {"None", "Low", "Medium", "High",
                                              "Very High"};
    return kWords[std::clamp(lvl, 0, 4)];
}
}  // namespace

void LedgerPage::layout(const PageSpace& ps, WidgetList& wl) const {
    // The right-page close control 146 (record
    // 0x7A93B4, LieutLeft fr62 22x21) — on right 7, 0x5E4500 psL495-505
    // closes the open report (0x5207F0: the Finances flag clears and the
    // map returns) and drops the selection (+5324 = +5332 = -1), while the
    // accountant VM person (+14108) is set. The EVADE TAX / AUDIT
    // chips moved to the left accountant page's retail 'g' / 729.
    {
        const core::World& w = bx_.app.world;
        const int hgi = human_gang_idx(w);
        const auto& all = w.entities().all();
        const std::uint32_t a1 =
            hgi >= 0 ? w.gangs()[static_cast<std::size_t>(hgi)]
                           .accountant_index1
                     : 0;
        if (a1 > 0 && a1 <= all.size() && all[a1 - 1].alive)
            wl.add(kLedgerCloseId,
                   {ps.BX(ui::kBLedgerClose), ps.BY(ui::kBLedgerClose),
                    ps.W(22), ps.W(21)},
                   [this] {
                       BookState& st = bx_.st;
                       bx_.cues.play(UiCue::Click);
                       if (st.acct_report == 0) {
                           st.acct_fin = false;
                           set_pages(st, bx_.confirm, st.left_mode,
                                     BookRight::Map);
                       } else if (st.acct_report == 3) {
                           st.acct_tax = false;
                       } else if (st.acct_report == 4) {
                           st.acct_audit = false;
                       }
                       st.acct_report = -1;
                   });
    }
    // No week markers. 0x474F80 draws none, and the records
    // 0x7A8FDC / 0x7ADCCC the old W19-5 markers sat on are table +5096 + 1396,
    // the LEFT accountant table, which is why the 800 run landed on the spine.
    // Retail has no ledger paging (0x5207F0 is the report close, not a page flip).
    // B24 removed the recode's banked weeks on PgUp / PgDn, by the user's decision.
}

// The body below is the spread's draw verbatim; the preamble binds its
// names to this page's context.
void LedgerPage::draw(const BookPaint& p) const {
    const core::World& world = bx_.app.world;
    const auto& pal = bx_.app.assets.pal;
    const Rgba kInk = bx_.inks.ink;
    const Rgba kInkBlue = bx_.inks.blue;
    const Rgba kInkRed = bx_.inks.red;
    const auto& mg_ll = bx_.app.assets.mg_ll;
    const auto putB = [&](const std::optional<assets::SpriteBank>& b0,
                          std::size_t fr, const ui::B& b) {
        p.putB(b0, fr, b);
    };
    const auto put = [&](const std::optional<assets::SpriteBank>& b0,
                         std::size_t fr, int x, int y) {
        p.put(b0, fr, x, y);
    };
    const auto text = [&](int x, int y, const std::string& t, Rgba ink) {
        p.text(x, y, t, ink);
    };
    const auto bk = [&](const std::optional<assets::SpriteBank>& b)
        -> const std::optional<assets::SpriteBank>& { return p.bk(b); };
    // Accountant ledger (mode 7 right, §7): named label rows at the
    // ctor positions, colour 146. Values come from the HUMAN gang's
    // weekly ledger snapshot (gang+0x4F0 block via the finance pass):
    // 3 income lanes, 4 expense lanes, the 20% boss levy and the
    // accountant's launder pool ("Risky money").
    const Rgba inkLedger = (*pal)[146];
    const auto& r = world.last_week();
    std::int64_t gang_cash = 0;   // treasury is 64-bit (GangDef::cash)
    long week_take = 0;
    std::size_t hg = 0;
    if (const int h8 = human_gang_idx(world); h8 >= 0) {
        hg = static_cast<std::size_t>(h8);
        gang_cash = world.gangs()[hg].cash;
        if (hg < r.gang_net.size()) week_take = r.gang_net[hg];
    }
    // The last rollover's snapshot; before week 1 it is all zeros.
    core::GangLedger led;
    if (hg < r.gang_ledgers.size()) led = r.gang_ledgers[hg];
    // 0x474F80 from its records (table +5100, 0x7A92C0 / 0x7ADFB0): the
    // plate, the plaque, each label + value at its dual berth. B23: the fill is
    // 0x51FA90 (v2 = panel+14088, v1 = gang). Every value's state-2 face is colour
    // 146 too, so a negative figure is NOT red; only Risk's and Risky money's
    // state 2 (176) and Wages' (179) differ, and those are not driven here.
    const auto label = [&](short x6, short y6, short x8, short y8, const char* t) {
        p.textB(ui::B{x6, y6, x8, y8}, t, inkLedger);
    };
    const auto value = [&](short x6, short y6, short x8, short y8, long long v) {
        p.textB(ui::B{x6, y6, x8, y8}, format_money(static_cast<int>(v)), inkLedger);
    };
    p.put_hotB(bx_.app.assets.mg_ar, 1, ui::B{330, 80, 408, 47});
    p.put_hotB(bx_.app.assets.mg_al1, 5, ui::B{330, 53, 417, 59});
    {
        // 0x51FA90 tail: this row (+264, colour 177) is the WEEK caption, not the
        // accountant's name: "Week %i" of the world week + 1, "Week %i of %i" in
        // the type-3 campaign.
        char wk[40];
        if (world.victory().type == 3 && world.victory().target_weeks > 0)
            std::snprintf(wk, sizeof(wk), "Week %u of %d", world.week() + 1,
                          world.victory().target_weeks);
        else
            std::snprintf(wk, sizeof(wk), "Week %u", world.week() + 1);
        p.textB(ui::B{346, 55, 430, 58}, wk, (*pal)[177]);
    }
    label(333, 83, 430, 80, "INCOME");
    label(331, 111, 417, 115, "Legal:");
    value(372, 111, 467, 115, led.legal_income);
    label(331, 139, 417, 149, "Illegal:");
    value(372, 139, 467, 149, led.illegal_income);
    label(331, 167, 417, 183, "Sales:");
    value(332, 182, 419, 200, led.sales_income);
    label(437, 209, 418, 235, "TOTAL:");
    value(378, 224, 435, 253, led.income_total());
    value(472, 224, 580, 253, led.expense_total());
    label(347, 252, 433, 288, "PROFIT:");
    value(470, 252, 594, 288, led.net());
    // v2[103] / v2[104] = gang +0x50C / +0x510, v2[105] = profit - paid.
    label(347, 281, 433, 323, "TAX DUE:");
    value(470, 281, 594, 323, led.levy_base);
    label(347, 308, 433, 357, "TAX PAID:");
    value(470, 308, 594, 357, led.levy_taken);
    label(347, 336, 433, 392, "Risky money");
    value(470, 336, 594, 392, world.gang_risky_money(hg));
    label(347, 350, 433, 409, "Risk:");
    p.textB(ui::B{470, 350, 594, 409}, ledger_risk_word(world.gang_risk_level(hg)),
            inkLedger);
    label(347, 378, 433, 444, "TOTAL PROFIT:");
    value(470, 378, 594, 444, led.net() - led.levy_taken);
    label(347, 392, 433, 461, "MONEY IN SAFE:");
    value(470, 392, 594, 461, gang_cash);
    // v2[111] = 0x6DD2A0, v2[110] = that less the cash.
    const std::int64_t wealth = world.gang_wealth_rating(hg);
    label(347, 406, 433, 478, "ASSETS:");
    value(470, 406, 594, 478, wealth - gang_cash);
    label(347, 436, 433, 513, "TOTAL WEALTH:");
    value(470, 436, 594, 513, wealth);
    label(452, 83, 568, 80, "OUTGOINGS:");
    label(451, 98, 568, 98, "Wages:");
    value(530, 98, 666, 98, led.wages_paid);
    label(451, 126, 568, 132, "Bribes:");
    value(530, 126, 666, 132, led.purchases_paid);
    // v2[109] = gang +0x508, v2[112] = gang +0x504.
    label(451, 154, 568, 166, "Purchases:");
    value(530, 154, 666, 166, led.setup_paid);
    label(451, 182, 568, 200, "Other Costs:");
    value(530, 182, 666, 200, led.protection_paid);
    // 0x474F80 L61-70: gang +0x51C picks the plaque beside OUTGOINGS: 0 fr2, 1 fr3,
    // nothing at the full-pay 2. (+1108 / +1114; the 800 berths differ.)
    if (led.pay_level == 0)
        p.put_hotB(bx_.app.assets.mg_ar, 2, ui::B{489, 105, 619, 108});
    else if (led.pay_level == 1)
        p.put_hotB(bx_.app.assets.mg_ar, 3, ui::B{489, 105, 665, 92});
    // The right-page close control 146 (LieutLeft fr62).
    putB(mg_ll, 62, ui::kBLedgerClose);
}

}  // namespace goc::game::ui::book
