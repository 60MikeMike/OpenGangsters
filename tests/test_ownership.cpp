// Commerce/ownership fidelity tests: the ORACLE TABLE below was computed by
// oracle straight from Scene1's section-1 tables +
// section-2 baked cell state with the byte-faithful i16 chains of
// (income 0x627A20 / costs 0x627C50 / value
// 0x627DE0, civilian-run, economy strength 100). The C++ Economy must
// reproduce every row exactly. Plus unit tests for the finance core (boss
// levy + accountant skim + wage ladder), the works drain, and the depot
// distribution/liquidation machine (gang_finance.cpp).
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

#include "core/economy/gang_finance.h"
#include "core/sim/save_state.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "hire_helper.h"
#include "data/scenario/scenario_load.h"
#include "sha256.h"
#include "stock_install.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::data::Bytes;

namespace {

struct OracleRow {
    int kind, fc, fr, lv, scale, stolen, cfeit, income, cost, value;
};

// One business of every Scene1 kind (first master in walk order).
const OracleRow kScene1Oracle[] = {    {0, 147, 28, 145, 91, 0, 0, 1074, 240, 7074},
    {1, 91, 16, 120, 81, 0, 0, 628, 210, 3606},
    {2, 76, 11, 117, 105, 0, 0, 885, 240, 6225},
    {3, 161, 33, 116, 113, 0, 0, 1046, 260, 7590},
    {4, 82, 11, 128, 85, 0, 0, 1318, 540, 6486},
    {5, 73, 27, 86, 113, 0, 0, 1176, 410, 7440},
    {6, 93, 11, 100, 117, 0, 0, 599, 180, 3651},
    {7, 76, 8, 67, 81, 0, 0, 314, 160, 2574},
    {8, 76, 7, 67, 107, 0, 0, 461, 150, 3255},
    {9, 102, 18, 114, 102, 0, 0, 694, 240, 4032},
    {10, 153, 48, 98, 94, 0, 0, 533, 200, 2949},
    {11, 108, 16, 111, 82, 0, 0, 395, 200, 1719},
    {12, 98, 18, 117, 94, 0, 0, 583, 220, 3231},
    {13, 103, 28, 139, 87, 0, 0, 579, 250, 2925},
    {14, 78, 12, 117, 118, 0, 0, 765, 220, 4815},
    {15, 121, 13, 112, 112, 0, 0, 1215, 570, 5421},
    {16, 56, 31, 45, 113, 0, 0, 221, 120, 3633},
    {17, 106, 7, 81, 111, 0, 0, 699, 180, 4755},
    {18, 107, 8, 81, 88, 0, 0, 489, 180, 2781},
    {19, 92, 18, 120, 104, 0, 0, 1494, 550, 7944},
    {20, 73, 38, 83, 111, 0, 0, 596, 180, 3804},
    {21, 77, 6, 67, 90, 0, 0, 401, 160, 2265},
    {22, 137, 28, 141, 116, 0, 0, 774, 240, 4716},
    {23, 63, 33, 68, 106, 0, 0, 622, 150, 4986},
    {24, 81, 16, 135, 108, 0, 0, 657, 230, 3741},
    {25, 112, 38, 131, 105, 0, 0, 864, 240, 5154},
    {26, 107, 18, 111, 110, 0, 0, 1368, 520, 8370},
    {27, 63, 28, 61, 102, 0, 0, 369, 160, 3897},
    {28, 101, 17, 114, 111, 0, 0, 451, 200, 1989},
    {29, 82, 13, 128, 84, 0, 0, 563, 240, 2859},
    {30, 143, 11, 68, 95, 0, 0, 182, 150, 4890},
    {31, 102, 13, 180, 97, 0, 0, 6070, 1544, 43626},
    {32, 76, 12, 117, 98, 0, 0, 567, 200, 3219},
    {34, 136, 11, 106, 96, 0, 0, 987, 190, 7593},
    {35, 123, 27, 132, 115, 0, 0, 737, 240, 4395},
    {36, 83, 26, 141, 95, 0, 0, 761, 280, 4137},
    {37, 121, 18, 126, 98, 0, 0, 679, 220, 4071},
    {38, 108, 12, 114, 85, 0, 0, 491, 200, 2565},
    {39, 78, 13, 117, 80, 0, 0, 462, 210, 2166},
    {40, 78, 7, 67, 86, 0, 0, 307, 180, 2247},
    {41, 96, 11, 115, 86, 0, 0, 580, 220, 3204},
    {42, 96, 13, 115, 95, 0, 0, 592, 210, 3312},
    {43, 117, 26, 133, 91, 0, 0, 585, 220, 3201},
    {44, 118, 16, 124, 91, 0, 0, 522, 200, 2832},
    {45, 108, 6, 81, 117, 0, 0, 706, 180, 4830},
    {46, 62, 28, 61, 89, 0, 0, 341, 180, 2985},
    {47, 128, 28, 135, 118, 0, 0, 1389, 320, 9621},
    {48, 91, 37, 152, 102, 0, 0, 2038, 700, 11370},
    {49, 111, 17, 112, 120, 0, 0, 753, 220, 4707},
    {50, 78, 11, 117, 96, 0, 0, 535, 220, 2745},
    {51, 108, 17, 111, 83, 0, 0, 541, 200, 3069},
    {52, 128, 18, 124, 113, 0, 0, 1187, 240, 9135},
    {53, 96, 12, 115, 111, 0, 0, 664, 210, 4014},
    {54, 126, 16, 124, 115, 0, 0, 766, 210, 4914},
    {55, 81, 13, 128, 108, 0, 0, 766, 240, 4572},
    {56, 121, 11, 112, 111, 0, 0, 481, 210, 2133},
    {57, 93, 16, 120, 88, 0, 0, 335, 200, 1107},
    {58, 97, 16, 117, 112, 0, 0, 780, 210, 5034},
    {59, 108, 8, 81, 98, 0, 0, 608, 170, 4008},
    {60, 98, 11, 115, 89, 0, 0, 535, 210, 2895},
    {61, 61, 28, 61, 118, 0, 0, 345, 150, 3417},
    {62, 118, 18, 124, 82, 0, 0, 625, 240, 3429},
    {63, 106, 12, 114, 81, 0, 0, 473, 210, 2313},
    {64, 138, 12, 106, 101, 0, 0, 658, 200, 4122},
    {65, 106, 11, 114, 90, 0, 0, 829, 220, 5691},
    {66, 78, 18, 132, 98, 0, 0, 889, 240, 5583},
    {67, 113, 27, 129, 114, 0, 0, 4776, 1244, 42084},
    {68, 103, 32, 160, 86, 0, 0, 3170, 1344, 14742},
    {69, 136, 18, 80, 93, 0, 0, 455, 160, 2655},
    {70, 93, 26, 128, 90, 0, 0, 960, 230, 6570},
    {71, 136, 27, 141, 100, 0, 0, 1359, 580, 6189},
    {72, 76, 17, 132, 108, 0, 0, 825, 240, 5097},
    {73, 72, 31, 95, 83, 0, 0, 957, 470, 5427},
    {74, 77, 11, 117, 106, 0, 0, 592, 200, 3438},
    {75, 111, 16, 112, 104, 0, 0, 714, 210, 4464},
    {76, 93, 12, 100, 87, 0, 0, 467, 190, 2463},
    {77, 78, 6, 67, 114, 0, 0, 383, 160, 3531},
    {78, 97, 18, 117, 117, 0, 0, 773, 210, 4977},
    {80, 108, 13, 114, 89, 0, 0, 549, 210, 2955},
    {81, 142, 13, 68, 86, 0, 0, 399, 150, 2337},
    {82, 108, 7, 81, 88, 0, 0, 503, 170, 3027},
    {83, 83, 12, 128, 84, 0, 0, 907, 250, 5913},
    {84, 93, 13, 100, 106, 0, 0, 553, 190, 3207},
    {85, 103, 16, 114, 97, 0, 0, 793, 230, 4983},
    {86, 112, 18, 112, 118, 0, 0, 672, 210, 3978},
    {87, 83, 13, 128, 86, 0, 0, 484, 230, 2352},
    {88, 117, 18, 124, 96, 0, 0, 629, 210, 3723},
    {89, 146, 27, 145, 80, 0, 0, 597, 250, 2919},
    {90, 106, 6, 81, 100, 0, 0, 534, 170, 3372},
    {91, 81, 32, 144, 82, 0, 0, 501, 260, 2427},
    {92, 121, 12, 112, 112, 0, 0, 652, 240, 3600},
    {93, 76, 6, 67, 115, 0, 0, 799, 180, 6609},
    {94, 143, 13, 68, 114, 0, 0, 584, 150, 4170},
    {95, 143, 28, 120, 91, 0, 0, 1167, 530, 5367},
    {96, 141, 17, 67, 109, 0, 0, 1273, 420, 10383},
    {97, 138, 11, 106, 90, 0, 0, 436, 190, 2160},
    {98, 126, 26, 135, 83, 0, 0, 480, 220, 2406},
    {99, 91, 12, 100, 115, 0, 0, 672, 190, 4416},
    {100, 106, 8, 81, 111, 0, 0, 575, 170, 3759},
    {101, 76, 13, 117, 100, 0, 0, 666, 210, 4044},
    {102, 91, 27, 128, 110, 0, 0, 2650, 544, 18954},
    {103, 96, 17, 117, 89, 0, 0, 1522, 650, 7848},
    {104, 73, 18, 90, 97, 0, 0, 610, 170, 4020},
    {105, 116, 17, 124, 107, 0, 0, 556, 200, 3024},
    {106, 141, 27, 120, 86, 0, 0, 519, 210, 2703},
    {107, 78, 8, 67, 98, 0, 0, 362, 160, 3246},
    {108, 91, 11, 100, 108, 0, 0, 525, 180, 2499},
    {109, 141, 11, 68, 114, 0, 0, 584, 150, 4170},
    {110, 96, 32, 129, 81, 0, 0, 1482, 660, 6342},
    {111, 97, 11, 115, 113, 0, 0, 661, 210, 3801},
    {112, 141, 13, 68, 89, 0, 0, 385, 140, 2265},
    {113, 98, 13, 115, 119, 0, 0, 825, 220, 5343},
    {114, 77, 18, 132, 104, 0, 0, 725, 240, 4119},
    {115, 66, 38, 71, 113, 0, 0, 175, 150, 4821},
    {116, 77, 13, 117, 117, 0, 0, 648, 200, 3780},
    {117, 108, 113, 67, 102, 0, 0, 1184, 720, 5382},
    {123, 108, 118, 66, 93, 0, 0, 1403, 640, 9309},
    {124, 118, 123, 28, 105, 0, 0, 505, 480, 15285},
    {125, 116, 111, 69, 93, 0, 0, 1521, 680, 10749},
    {126, 111, 111, 67, 98, 0, 0, 1473, 720, 9399},
    {127, 96, 111, 66, 108, 0, 0, 1738, 640, 13770},
    {128, 128, 126, 60, 98, 0, 0, 1022, 480, 8154},
    {129, 101, 126, 67, 90, 0, 0, 1608, 640, 12216},
    {130, 126, 106, 52, 100, 0, 0, 1120, 560, 8706},
    {131, 101, 118, 71, 117, 0, 0, 2015, 540, 18213},
    {132, 128, 116, 65, 84, 0, 0, 1365, 560, 9645},
    {133, 136, 133, 61, 117, 0, 0, 1145, 500, 6987},
    {135, 126, 111, 50, 118, 0, 0, 1473, 560, 13749},
    {139, 128, 36, 147, 101, 0, 0, 4507, 924, 27231},
    {141, 146, 126, 47, 109, 0, 0, 794, 440, 12108},
    {142, 96, 28, 118, 107, 0, 0, 3549, 880, 24021},
    {143, 101, 113, 66, 113, 0, 0, 1656, 640, 12912},
    {144, 143, 128, 54, 112, 0, 0, 1704, 600, 18282},
    {147, 136, 126, 67, 87, 0, 0, 1293, 560, 9279},
    {148, 123, 113, 52, 90, 0, 0, 1059, 480, 8667},
    {170, 131, 2, 65, 117, 0, 0, 1513, 520, 10311},
};

bool install_present() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

std::optional<goc::core::World> scene1_world() {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat",
                    std::ios::binary);
    if (!f) return std::nullopt;
    Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    if (!goc::data::parse_sections(decomp, secs)) return std::nullopt;
    goc::core::World w;
    if (!w.load(secs)) return std::nullopt;
    return w;
}

inline int i16w(long long v) { return static_cast<std::int16_t>(v); }

}  // namespace

// ---- the oracle table: income/cost/value for one business of every kind ----

GOC_TEST(ownership_oracle_income_cost_value_all_kinds) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = scene1_world();
    EXPECT(w.has_value());
    if (!w) return;
    const goc::core::Economy* eco = w->economy();
    EXPECT(eco != nullptr);
    if (!eco) return;
    const goc::core::CityGrid& grid = *w->grid();

    int rows = 0, income_ok = 0, cost_ok = 0, value_ok = 0, cells_ok = 0;
    for (const OracleRow& r : kScene1Oracle) {
        ++rows;
        // The oracle's cell must exist at the recorded fine coords with the
        // recorded kind/LV/scale — validates the section-2 coordinate walk.
        const goc::core::Cell* c = grid.at(static_cast<std::uint32_t>(r.fc),
                                           static_cast<std::uint32_t>(r.fr));
        if (c && c->biz_kind == r.kind && c->land_value == r.lv &&
            c->biz_size == r.scale)
            ++cells_ok;

        goc::core::BusinessContext ctx;
        ctx.kind = r.kind;
        ctx.land_value = r.lv;
        ctx.scale = r.scale;
        ctx.stolen_stock = r.stolen;
        ctx.cfeit_stock = r.cfeit;
        const int income = eco->weekly_income(ctx);
        const int cost = eco->weekly_cost(ctx);
        if (income == r.income) ++income_ok;
        else std::printf("  kind %d: income %d != oracle %d\n", r.kind, income,
                         r.income);
        if (cost == r.cost) ++cost_ok;
        else std::printf("  kind %d: cost %d != oracle %d\n", r.kind, cost,
                         r.cost);
        const int profit = i16w(static_cast<long long>(income) - cost);
        const int value = eco->value(ctx, profit);
        if (value == r.value) ++value_ok;
        else std::printf("  kind %d: value %d != oracle %d\n", r.kind, value,
                         r.value);
    }
    std::printf("  oracle rows %d: income %d, cost %d, value %d, cells %d\n",
                rows, income_ok, cost_ok, value_ok, cells_ok);
    EXPECT_EQ(income_ok, rows);
    EXPECT_EQ(cost_ok, rows);
    EXPECT_EQ(value_ok, rows);
    EXPECT_EQ(cells_ok, rows);
}

// ---- finance core: boss levy, accountant skim, wage ladder -----------------

GOC_TEST(ownership_finance_levy_and_skim) {
    using namespace goc::core;
    std::vector<GangDef> gangs(2);
    gangs[0].active = true;
    gangs[0].cash = 10000;
    gangs[0].ledger.legal_income = 800;
    gangs[0].ledger.illegal_income = 300;
    gangs[0].ledger.sales_income = 100;
    gangs[0].ledger.setup_paid = 150;
    gangs[0].ledger.protection_paid = 50;
    // -> net = 1200 - 200 = 1000; levy base = 200.
    gangs[1].active = true;
    gangs[1].cash = 10000;
    gangs[1].ledger.legal_income = 500;   // net 500 -> levy 100, with skim

    EntityStore ents;
    Entity acct;                     // gang 1's accountant halves the levy
    acct.kind = EntityKind::Person;
    acct.raw_tag = 26;
    acct.gang = 1;
    acct.stealth = 128;              // skill 128/256 = half
    ents.add(acct);
    // Re-pin: the skim belongs to the RETAINED accountant only
    // (gang+0x488 — the old pass took any tag-26 member); gang 1 is AI, so
    // he skims without an evade toggle.
    gangs[1].accountant_index1 = 1;

    PoliticsState pol;
    std::vector<GangLedger> snap;
    weekly_finance_pass(gangs, ents, nullptr, &pol, nullptr, &snap);

    EXPECT_EQ(snap.size(), 2u);
    EXPECT_EQ(static_cast<long long>(snap[0].levy_base), 200);
    EXPECT_EQ(static_cast<long long>(snap[0].levy_taken), 200);
    EXPECT_EQ(static_cast<long long>(gangs[0].cash), 10000 - 200);
    EXPECT_EQ(static_cast<long long>(pol.tax_paid[0]), 200);
    // Accountant: skim = 100*128/256 = 50 -> levy taken 50, launder pool 50.
    EXPECT_EQ(static_cast<long long>(snap[1].levy_base), 100);
    EXPECT_EQ(static_cast<long long>(snap[1].levy_taken), 50);
    EXPECT_EQ(static_cast<long long>(gangs[1].cash), 10000 - 50);
    EXPECT_EQ(static_cast<long long>(gangs[1].ledger.launder_pool), 50);
    // Re-pin: the finance core does NOT reset the block (retail
    // zeroes it after the whole rollover — 0x6D6860 / 0x6D6070 from 0x7669D0;
    // the old pin encoded the in-core reset): the lanes still hold the week.
    EXPECT_EQ(static_cast<long long>(gangs[0].ledger.levy_base), 200);
    EXPECT_EQ(gangs[0].ledger.legal_income, snap[0].legal_income);
}

// + (0x6CFB30 L1266-1291 + 0x4BF180 + 0x4BEF30): the skim gate
// is the RETAINED accountant (+0x488) AND (his evade toggle OR an AI gang);
// an arrested accountant skims nothing; skim = base*skill/256 lands in the
// launder pool and this week's evasion-ring slot (the accountant weekly
// advances slot = (slot+1)&15 and zeroes it first); levy - skim leaves the
// treasury EVERY week — evading never defers the levy into tax_due.
GOC_TEST(ownership_law5_levy_skim_gate_ring_no_arrears) {
    using namespace goc::core;
    std::vector<GangDef> gangs(4);
    for (auto& gd : gangs) {
        gd.active = true;
        gd.cash = 10000;
    }
    gangs[2].human = true;
    gangs[3].human = true;
    EntityStore ents;
    for (int g = 0; g < 4; ++g) {
        Entity a;
        a.kind = EntityKind::Person;
        a.raw_tag = 26;
        a.gang = g;
        a.stealth = 128;             // skim = half the levy base
        ents.add(a);
    }
    gangs[0].accountant_index1 = 1;  // AI, retained: always skims
    // gang 1: AI with an UNRETAINED tag-26 member — no skim.
    gangs[2].accountant_index1 = 3;  // human, retained, NOT evading
    gangs[3].accountant_index1 = 4;  // human, retained, evading
    PoliticsState pol;
    pol.tax_evading[3] = true;
    const auto week = [&] {
        for (auto& gd : gangs) gd.ledger.legal_income = 1000;   // base 200
        std::vector<GangLedger> snap;
        weekly_finance_pass(gangs, ents, nullptr, &pol, nullptr, &snap);
        return snap;
    };
    auto snap = week();
    const auto& all = ents.all();
    const long long taken[4] = {100, 200, 200, 100};
    for (std::size_t g = 0; g < 4; ++g) {
        EXPECT_EQ(static_cast<long long>(snap[g].levy_base), 200);
        EXPECT_EQ(static_cast<long long>(snap[g].levy_taken), taken[g]);
        // No arrears: the treasury pays levy - skim this very week.
        EXPECT_EQ(static_cast<long long>(gangs[g].cash), 10000 - taken[g]);
        EXPECT_EQ(static_cast<long long>(pol.tax_due[g]), 0);
        EXPECT_EQ(static_cast<long long>(gangs[g].ledger.launder_pool),
                  200 - taken[g]);
    }
    // Ring: the retained accountants advanced to slot 1; the skimmers hold
    // this week's cut there, the non-skimmer a zeroed slot; the unretained
    // tag-26 never ran the accountant weekly.
    EXPECT_EQ(static_cast<int>(all[0].evasion_slot), 1);
    EXPECT_EQ(all[0].evasion_ring[1], 100);
    EXPECT_EQ(static_cast<int>(all[1].evasion_slot), 0);
    EXPECT_EQ(all[1].evasion_ring[1], 0);
    EXPECT_EQ(static_cast<int>(all[2].evasion_slot), 1);
    EXPECT_EQ(all[2].evasion_ring[1], 0);
    EXPECT_EQ(all[3].evasion_ring[1], 100);
    // An arrested accountant skims nothing: the full levy is taken and his
    // freshly zeroed slot 2 stays 0 (slot 1 keeps last week's cut).
    const_cast<Entity&>(all[0]).arrested = true;
    snap = week();
    EXPECT_EQ(static_cast<long long>(snap[0].levy_taken), 200);
    EXPECT_EQ(static_cast<int>(all[0].evasion_slot), 2);
    EXPECT_EQ(all[0].evasion_ring[2], 0);
    EXPECT_EQ(all[0].evasion_ring[1], 100);
    // 16 weeks wrap the ring: slot 2 + 16 -> 2, every slot rewritten.
    const_cast<Entity&>(all[0]).arrested = false;
    for (int k = 0; k < 16; ++k) week();
    EXPECT_EQ(static_cast<int>(all[0].evasion_slot), 2);
    for (const std::int32_t v : all[0].evasion_ring) EXPECT_EQ(v, 100);
}

// (0x4BEF30): the retained accountant's weekly launders the pool DOWN
// before the levy — pool += legal * skill / -31 (C truncation, the raw lane:
// a loss week grows it), floor 0 — while he is at large; the week's skim
// then adds back. Pool 20000, legal 3100, skill 128: -12800 -> 7200, levy
// base 620, skim 310 -> 7510. A legal loss of 310 grows the pool by 1280.
GOC_TEST(ownership_econ5_accountant_launders_the_pool_down) {
    using namespace goc::core;
    std::vector<GangDef> gangs(1);
    gangs[0].active = true;
    gangs[0].cash = 100000;
    gangs[0].ledger.launder_pool = 20000;
    EntityStore ents;
    Entity a;
    a.kind = EntityKind::Person;
    a.raw_tag = 26;
    a.gang = 0;
    a.stealth = 128;
    ents.add(a);
    gangs[0].accountant_index1 = 1;   // AI gang: he skims every week
    gangs[0].ledger.legal_income = 3100;
    weekly_finance_pass(gangs, ents, nullptr, nullptr, nullptr, nullptr);
    EXPECT_EQ(static_cast<long long>(gangs[0].ledger.launder_pool), 7510);
    // A loss week: -310 * 128 / -31 = +1280; net < 0 -> no levy, no skim.
    gangs[0].ledger.legal_income = -310;
    weekly_finance_pass(gangs, ents, nullptr, nullptr, nullptr, nullptr);
    EXPECT_EQ(static_cast<long long>(gangs[0].ledger.launder_pool), 8790);
    // Arrested: neither the drain nor the skim runs.
    const_cast<Entity&>(ents.all()[0]).arrested = true;
    gangs[0].ledger.legal_income = 3100;
    weekly_finance_pass(gangs, ents, nullptr, nullptr, nullptr, nullptr);
    EXPECT_EQ(static_cast<long long>(gangs[0].ledger.launder_pool), 8790);
    // The floor: a big legal week drains the pool to 0, then this week's
    // skim lands on top (base 20% of 100000 = 20000, skim 10000).
    const_cast<Entity&>(ents.all()[0]).arrested = false;
    gangs[0].ledger.legal_income = 100000;
    weekly_finance_pass(gangs, ents, nullptr, nullptr, nullptr, nullptr);
    EXPECT_EQ(static_cast<long long>(gangs[0].ledger.launder_pool), 10000);
}

// = (0x6CFB30 @0x6D130D `add [ecx+44h], al`): the launder heat
// is a PLAIN u8 add over the gang's premises — an empty pool (-1) wraps the
// covert (authored 0) O'Malley HQ to 255 after one week; a pool of $300,000
// adds only the low byte of its 299 rise (+43).
GOC_TEST(ownership_law14_launder_heat_wraps_the_byte) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = scene1_world();
    EXPECT(w.has_value());
    if (!w) return;
    auto& cells = const_cast<goc::core::CityGrid&>(*w->grid()).cells_mutable();
    goc::core::Cell* covert = nullptr;
    for (auto& c : cells)
        if (c.type == 2 && c.premises && c.premises->suspicion == 0)
            covert = &c;
    EXPECT(covert != nullptr);
    if (!covert) return;
    const auto g = static_cast<std::size_t>(covert->premises->owner_gang);
    auto& gangs = const_cast<std::vector<goc::core::GangDef>&>(w->gangs());
    auto& ents = const_cast<goc::core::EntityStore&>(w->entities());
    auto& grid = const_cast<goc::core::CityGrid&>(*w->grid());
    const auto week = [&](std::int64_t pool) {
        for (auto& gd : gangs) gd.ledger.legal_income = 0;
        gangs[g].ledger.launder_pool = pool;
        goc::core::weekly_finance_pass(gangs, ents, &grid, nullptr, nullptr,
                                       nullptr);
    };
    week(0);
    std::printf("  covert HQ prominence after an empty-pool week: %u\n",
                covert->premises->suspicion);
    EXPECT_EQ(static_cast<int>(covert->premises->suspicion), 255);
    week(0);
    EXPECT_EQ(static_cast<int>(covert->premises->suspicion), 254);
    week(1500);   // (1500-1000)/1000 = 0: untouched
    EXPECT_EQ(static_cast<int>(covert->premises->suspicion), 254);
    covert->premises->suspicion = 10;
    week(300000);  // rise 299 -> al = 43
    EXPECT_EQ(static_cast<int>(covert->premises->suspicion), 53);
}

// (0x627A20 `!vt+0xA8` early-out + 0x627C50's racket arm): a master
// that lost its occupier but still carries a racket earns nothing and pays
// its full running cost — its week's profit is exactly -cost.
GOC_TEST(ownership_econ10_racketed_cell_without_occupier_only_costs) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = scene1_world();
    EXPECT(w.has_value());
    if (!w || !w->economy()) return;
    auto& cells = const_cast<goc::core::CityGrid&>(*w->grid()).cells_mutable();
    goc::core::Cell* cell = nullptr;
    for (auto& c : cells)
        if (c.is_business() && c.master_col == 0xFFFF &&
            c.master_row == 0xFFFF && c.racket_gang >= 0 &&
            c.runner_gang < 0 && c.runner_entity == 0 && c.closed_weeks == 0 &&
            c.works_weeks == 0 && !c.premises) {
            cell = &c;
            break;
        }
    EXPECT(cell != nullptr);
    if (!cell) return;
    cell->occupied = false;   // the shopkeeper is gone; the racket stays
    cell->biz_till = 5000;
    goc::core::BusinessContext ctx;
    ctx.kind = cell->biz_kind;
    ctx.land_value = cell->land_value;
    ctx.scale = cell->biz_size;
    const int cost = w->economy()->weekly_cost(ctx);
    EXPECT(cost > 0);
    w->set_ticks_per_week(200);
    w->scheduler().set_speed_level(0);
    const std::uint32_t wk = w->week();
    int guard = 0;
    while (w->week() == wk && ++guard < 100000) w->advance(0.002);
    std::printf("  occupier-less racketed master: profit %d (cost %d), till "
                "%d\n",
                cell->biz_profit, cost, cell->biz_till);
    EXPECT_EQ(static_cast<int>(cell->biz_profit), -cost);
    // (A mid-week protection collection can take from the till too.)
    EXPECT(cell->biz_till <= 5000 - cost);
}

// (0x627A20's vt+0xC8 works gate + 0x627C50's IC drop): an occupied
// civilian business put under works (state 4, the order-build stanza) books
// a week of exactly -RC — no income, no inherent cost — and keeps its stock.
GOC_TEST(ownership_econ2_business_under_works_trades_at_minus_rc) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = scene1_world();
    EXPECT(w.has_value());
    if (!w || !w->economy()) return;
    auto& cells = const_cast<goc::core::CityGrid&>(*w->grid()).cells_mutable();
    goc::core::Cell* cell = nullptr;
    for (auto& c : cells)
        if (c.is_business() && c.master_col == 0xFFFF &&
            c.master_row == 0xFFFF && c.occupied && c.racket_gang < 0 &&
            c.runner_gang < 0 && c.runner_entity == 0 && c.closed_weeks == 0 &&
            c.works_weeks == 0 && c.works_state == 0 && !c.premises &&
            w->economy()->valid_kind(c.biz_kind) &&
            w->econ_state()->records[c.biz_kind].inherent_costs > 0) {
            cell = &c;
            break;
        }
    EXPECT(cell != nullptr);
    if (!cell) return;
    cell->works_state = 4;
    cell->works_weeks = 3;
    cell->biz_till = 5000;
    cell->biz_stock_stolen = 40;
    goc::core::BusinessContext ctx;
    ctx.kind = cell->biz_kind;
    ctx.land_value = cell->land_value;
    ctx.scale = cell->biz_size;
    const int full = w->economy()->weekly_cost(ctx);
    ctx.works_active = true;
    const int rc_only = w->economy()->weekly_cost(ctx);
    EXPECT(rc_only < full);
    w->set_ticks_per_week(200);
    w->scheduler().set_speed_level(0);
    const std::uint32_t wk = w->week();
    int guard = 0;
    while (w->week() == wk && ++guard < 100000) w->advance(0.002);
    std::printf("  business under works: profit %d (RC-only %d, full %d), "
                "works %u/%u\n",
                cell->biz_profit, rc_only, full,
                static_cast<unsigned>(cell->works_state),
                static_cast<unsigned>(cell->works_weeks));
    EXPECT_EQ(static_cast<int>(cell->biz_profit), -rc_only);
    EXPECT_EQ(static_cast<int>(cell->biz_stock_stolen), 40);
    EXPECT_EQ(static_cast<int>(cell->works_state), 4);   // still building
}

// 0x6DD2A0 over the 0x6E0890 lists (the S2 handoff's "port it whole"): a
// gang-run legal master adds vt+0xE0 = 0x626CA0 = 6/5 of its 0x627DE0 asset
// value (the +0x28 bit-4 flag an occupier install clears); works state 3, a
// booked shutdown or a running +0x34 timer drop it from the list; a gang
// warehouse adds 0x52C8D0 (the premises quote), a charity 0x55EBF0 (the
// small-premises quote); an owned premises adds 0x6ED5A0 = 0x527530(15),
// the block's empty-land quote 6*ELC/5, not its setup cost.
GOC_TEST(ownership_wealth_rating_business_and_premises_terms) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = scene1_world();
    EXPECT(w.has_value());
    if (!w || !w->economy()) return;
    auto& cells = const_cast<goc::core::CityGrid&>(*w->grid()).cells_mutable();
    // The gang that owns the first premises (every stock gang has its HQ).
    goc::core::Cell* prem = nullptr;
    for (auto& c : cells)
        if (c.premises && c.premises->owner_gang >= 0 &&
            c.premises->owner_gang < 4 && !c.is_business()) {
            prem = &c;
            break;
        }
    if (!prem)
        for (auto& c : cells)
            if (c.premises && c.premises->owner_gang >= 0 &&
                c.premises->owner_gang < 4) {
                prem = &c;
                break;
            }
    EXPECT(prem != nullptr);
    if (!prem) return;
    const auto g = static_cast<std::size_t>(prem->premises->owner_gang);
    const std::size_t h = (g + 1) % 4;
    const auto free_master = [&](int type) -> goc::core::Cell* {
        for (auto& c : cells)
            if (c.type == type && c.master_col == 0xFFFF &&
                c.master_row == 0xFFFF && c.runner_gang < 0 && !c.premises &&
                c.works_state == 0 && c.closed_weeks == 0 &&
                c.pending_disposal() == 0 &&
                (type != 3 || w->economy()->valid_kind(c.biz_kind)))
                return &c;
        return nullptr;
    };
    goc::core::Cell* biz = free_master(3);
    EXPECT(biz != nullptr);
    if (!biz) return;
    const std::int64_t base = w->gang_wealth_rating(g);
    const auto delta = [&]() {
        return static_cast<long long>(w->gang_wealth_rating(g) - base);
    };
    biz->runner_gang = static_cast<std::int8_t>(g);
    const int val = w->sale_value_at(biz->fine_col, biz->fine_row);
    EXPECT(val > 0);
    EXPECT_EQ(delta(), 6LL * val / 5);
    biz->works_state = 3;          // full rebuild: off the 0x6E0890 list
    EXPECT_EQ(delta(), 0LL);
    biz->works_state = 0;
    biz->order_flags = static_cast<std::uint16_t>((biz->order_flags & ~0x100u) | 0xC0u);     // booked shutdown (+0x88 bit 7)
    EXPECT_EQ(delta(), 0LL);
    // W2 (main's approval): a booked sale with no shut left standing - the 0x280 clear,
    // then the Sell 0x686740 write.
    biz->order_flags = static_cast<std::uint16_t>(((biz->order_flags & ~0x280u) & 0xFCBFu) | 0x240u);     // a booked sale keeps it listed
    EXPECT_EQ(delta(), 6LL * val / 5);
    biz->order_flags = static_cast<std::uint16_t>(biz->order_flags & ~0x280u);
    biz->closed_weeks = 2;         // the +0x34 timer runs
    EXPECT_EQ(delta(), 0LL);
    biz->closed_weeks = 0;
    biz->runner_gang = -1;
    EXPECT_EQ(delta(), 0LL);
    // A gang warehouse / charity: the premises / small-premises quotes.
    if (goc::core::Cell* wh = free_master(6)) {
        wh->runner_gang = static_cast<std::int8_t>(g);
        EXPECT_EQ(delta(), static_cast<long long>(
                               goc::core::Economy::quote_premises(
                                   wh->land_value, false)));
        wh->runner_gang = -1;
    }
    if (goc::core::Cell* ch = free_master(7)) {
        ch->runner_gang = static_cast<std::int8_t>(g);
        EXPECT_EQ(delta(), static_cast<long long>(
                               goc::core::Economy::quote_small_premises(
                                   ch->land_value, false)));
        ch->runner_gang = -1;
    }
    // The owned premises moves between gangs: exactly its land quote.
    const std::int64_t hb = w->gang_wealth_rating(h);
    prem->premises->owner_gang = static_cast<std::int8_t>(h);
    const int q = w->economy()->quote_empty_land(prem->land_value);
    EXPECT(q > 0);
    std::printf("  business %d -> +%lld; premises quote %d (setup %d)\n",
                val, 6LL * val / 5, q,
                w->econ_state()->illegal_records[prem->premises->ill_type]
                    .setup_cost);
    EXPECT_EQ(static_cast<long long>(base - w->gang_wealth_rating(g)),
              static_cast<long long>(q));
    EXPECT_EQ(static_cast<long long>(w->gang_wealth_rating(h) - hb),
              static_cast<long long>(q));
}

// / (0x667DA0 reads +1248 + +1264 + +1268; 0x6D6860
// @0x6D6AA2 zeroes those lanes every week): the HoF crime composite is the
// +1248 high-water plus the CURRENT week's legal + illegal lanes. On the
// Scene1 import it is the authored base (g0: 1117) plus the s6-9 ledger rows
// ONCE; across rollovers it tracks max(weekly legal + illegal) + the live
// week, never a lifetime sum.
GOC_TEST(ownership_econ7_hof_crime_composite_high_water_plus_week) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = scene1_world();
    EXPECT(w.has_value());
    if (!w) return;
    const auto lanes = [&](std::size_t g) {
        const auto& l = w->gangs()[g].ledger;
        return l.legal_income + l.illegal_income;
    };
    EXPECT_EQ(static_cast<long long>(w->hof_crime_composite(0) - lanes(0)),
              1117LL);
    std::int64_t hw[4] = {};
    for (std::size_t g = 0; g < 4; ++g)
        hw[g] = w->hof_crime_composite(g) - lanes(g);
    w->set_ticks_per_week(200);
    w->scheduler().set_speed_level(0);
    for (int k = 0; k < 3; ++k) {
        const std::uint32_t wk = w->week();
        int guard = 0;
        while (w->week() == wk && ++guard < 100000) w->advance(0.002);
        const auto& snap = w->last_week().gang_ledgers;
        for (std::size_t g = 0; g < 4 && g < snap.size(); ++g) {
            const auto v32 = static_cast<std::int32_t>(
                snap[g].legal_income + snap[g].illegal_income);
            if (hw[g] < v32) hw[g] = v32;   // the int32 raise
            EXPECT_EQ(static_cast<long long>(w->hof_crime_composite(g)),
                      static_cast<long long>(hw[g] + lanes(g)));
        }
    }
    std::printf("  g0 composite after 3 weeks: %lld (high-water %lld)\n",
                static_cast<long long>(w->hof_crime_composite(0)),
                static_cast<long long>(hw[0]));
}

// 0x627A20's flag-window arm (`vt+0x88 & 0xE0`): the booked Sell (0x686740
// `& 0xFCBF | 0x240`) sets window bit 6, so the managed business's final
// money tick before the settle earns nothing and pays its full bill (IC
// included — 0x627C50 never reads the window); an unbooked twin earns.
GOC_TEST(ownership_booked_sale_final_tick_earns_nothing) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = scene1_world();
    EXPECT(w.has_value());
    if (!w || !w->economy()) return;
    auto& cells = const_cast<goc::core::CityGrid&>(*w->grid()).cells_mutable();
    auto& all = const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();
    std::size_t human = 0;
    for (std::size_t k = 0; k < w->gangs().size(); ++k)
        if (w->gangs()[k].human) { human = k; break; }
    const int g = static_cast<int>(human);
    std::vector<goc::core::Cell*> biz;
    for (auto& c : cells)
        if ((c.type == 3 || c.type == 9) && c.master_col == 0xFFFF &&
            c.master_row == 0xFFFF && c.occupied && c.runner_gang < 0 &&
            c.runner_entity == 0 && c.racket_gang < 0 && !c.premises &&
            c.works_state == 0 && c.closed_weeks == 0 &&
            c.pending_disposal() == 0 && w->economy()->valid_kind(c.biz_kind)) {
            biz.push_back(&c);
            if (biz.size() == 2) break;
        }
    std::vector<std::size_t> mgr;
    for (std::size_t i = 0; i < all.size() && mgr.size() < 2; ++i)
        if (all[i].kind == goc::core::EntityKind::Person && all[i].alive &&
            all[i].gang == g && all[i].raw_tag >= 26 && all[i].raw_tag <= 30)
            mgr.push_back(i);
    EXPECT(biz.size() == 2 && mgr.size() == 2);
    if (biz.size() != 2 || mgr.size() != 2) return;
    int cost[2] = {0, 0};
    for (int k = 0; k < 2; ++k) {
        biz[k]->runner_gang = static_cast<std::int8_t>(g);
        biz[k]->runner_entity = static_cast<std::uint32_t>(mgr[k]) + 1;
        biz[k]->biz_till = 5000;
        goc::core::BusinessContext ctx;
        ctx.kind = biz[k]->biz_kind;
        ctx.land_value = biz[k]->land_value;
        ctx.scale = biz[k]->biz_size;
        cost[k] = w->economy()->weekly_cost(ctx);
    }
    EXPECT(w->book_sale(biz[0]->fine_col, biz[0]->fine_row, g) ==
           goc::core::World::DisposalRefusal::Ok);
    w->set_ticks_per_week(200);
    w->scheduler().set_speed_level(0);
    const std::uint32_t wk = w->week();
    int guard = 0;
    while (w->week() == wk && ++guard < 100000) w->advance(0.002);
    std::printf("  booked: profit %d (cost %d); twin: profit %d (cost %d)\n",
                biz[0]->biz_profit, cost[0], biz[1]->biz_profit, cost[1]);
    EXPECT_EQ(static_cast<int>(biz[0]->runner_gang), -1);   // sold
    EXPECT_EQ(static_cast<int>(biz[0]->pending_disposal()), 0);
    EXPECT_EQ(static_cast<int>(biz[0]->biz_profit), -cost[0]);
    EXPECT(static_cast<int>(biz[1]->biz_profit) > -cost[1]);   // it earned
}

// One economy-strength byte (city+0xA04) — the sandbox knob reaches
// the live table copy the illegal income (0x6ED5C0), the warehouse lane and
// the type-2 quote read, not only the legal lane.
GOC_TEST(ownership_econ3_strength_knob_reaches_every_lane) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = scene1_world();
    EXPECT(w.has_value());
    if (!w || !w->economy()) return;
    for (const int pct : {80, 120, 100}) {
        w->set_economy_strength(pct);
        EXPECT_EQ(w->economy_strength(), pct);
        EXPECT_EQ(w->econ_state()->strength_pct, pct);
        EXPECT_EQ(w->economy()->state().strength_pct, pct);   // same table
    }
}

// (0x6CFB30 L1292-1297): the +0x518 AI budget is stored signed —
// cash 1000, full wages 800 -> treasury 200, free 200 - 800 = -600: the
// Passive (0) branch keeps -300, an active difficulty 4/5 = -480.
GOC_TEST(ownership_econ20_ai_budget_is_signed) {
    using namespace goc::core;
    for (const int opp : {0, 1}) {
        std::vector<GangDef> gangs(1);
        gangs[0].active = true;
        gangs[0].cash = 1000;
        EntityStore ents;
        Entity e;
        e.kind = EntityKind::Person;
        e.raw_tag = 29;
        e.gang = 0;
        e.wage = 800;
        ents.add(e);
        std::vector<GangLedger> snap;
        weekly_finance_pass(gangs, ents, nullptr, nullptr, nullptr, &snap, opp);
        EXPECT_EQ(static_cast<long long>(gangs[0].cash), 200);
        EXPECT_EQ(static_cast<long long>(gangs[0].ledger.ai_budget),
                  opp ? -480 : -300);
    }
}

// (0x6D3B20): the wage bill walks the gang's lists with no position
// test — a member riding in a car and one held at a station are billed with
// the rest (the old on_map() gate gave riders a free week); a dead member is
// not.
GOC_TEST(ownership_econ4_wage_bill_includes_riders_and_held) {
    using namespace goc::core;
    std::vector<GangDef> gangs(1);
    gangs[0].active = true;
    gangs[0].cash = 1000;
    EntityStore ents;
    const auto member = [&](bool aboard, bool custody, bool alive) {
        Entity e;
        e.kind = EntityKind::Person;
        e.raw_tag = 29;
        e.gang = 0;
        e.wage = 100;
        e.aboard = aboard;
        e.custody = custody;
        e.alive = alive;
        ents.add(e);
    };
    member(false, false, true);   // on foot
    member(true, false, true);    // riding: billed
    member(false, true, true);    // held: billed
    member(false, false, false);  // dead: not billed
    std::vector<GangLedger> snap;
    weekly_finance_pass(gangs, ents, nullptr, nullptr, nullptr, &snap);
    EXPECT_EQ(static_cast<long long>(snap[0].wages_paid), 300);
    EXPECT_EQ(static_cast<long long>(gangs[0].cash), 700);
    EXPECT_EQ(static_cast<int>(snap[0].pay_level), 2);
}

// (0x626DC0 civilian branch, LABEL_9 `++this[45]`): a civilian-run
// master whose till stays >= 0 counts the week on its +0x5A word too — one
// live rollover advances every non-closing civilian master by exactly one.
GOC_TEST(ownership_econ19_civilian_week_counter) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = scene1_world();
    EXPECT(w.has_value());
    if (!w) return;
    auto& cells = const_cast<goc::core::CityGrid&>(*w->grid()).cells_mutable();
    std::vector<std::size_t> civ;
    std::vector<std::uint16_t> before;
    for (std::size_t i = 0; i < cells.size(); ++i) {
        const auto& c = cells[i];
        if (!c.is_business() || c.master_col != 0xFFFF ||
            c.master_row != 0xFFFF)
            continue;
        if (c.runner_gang >= 0 || c.runner_entity != 0 || !c.occupied ||
            c.closed_weeks != 0 || c.works_weeks != 0)
            continue;
        civ.push_back(i);
        before.push_back(c.biz_weeks_owned);
    }
    EXPECT(!civ.empty());
    w->set_ticks_per_week(200);
    w->scheduler().set_speed_level(0);
    const std::uint32_t wk = w->week();
    int guard = 0;
    while (w->week() == wk && ++guard < 100000) w->advance(0.002);
    int open = 0, counted = 0;
    for (std::size_t k = 0; k < civ.size(); ++k) {
        const auto& c = cells[civ[k]];
        if (c.runner_gang >= 0 || c.runner_entity != 0) continue;  // bought
        if (c.closed_weeks != 0) continue;   // closed this week: no count
        ++open;
        if (c.biz_weeks_owned == before[k] + 1) ++counted;
    }
    std::printf("  civilian masters still open %d, counted %d\n", open,
                counted);
    EXPECT(open > 0);
    EXPECT_EQ(counted, open);
}

GOC_TEST(ownership_finance_wage_ladder) {
    using namespace goc::core;
    const auto crew = [](int gang, int wage, std::uint8_t loyalty) {
        Entity e;
        e.kind = EntityKind::Person;
        e.raw_tag = 29;
        e.gang = gang;
        e.wage = static_cast<std::uint16_t>(wage);
        e.loyalty = loyalty;
        return e;
    };
    std::vector<GangDef> gangs(3);
    for (auto& g : gangs) { g.active = true; }
    gangs[0].cash = 1000;   // rich: full pay (bill 100)
    gangs[1].cash = 60;     // can pay half of 100
    gangs[2].cash = 10;     // broke: nobody paid
    EntityStore ents;
    for (int g = 0; g < 3; ++g) ents.add(crew(g, 100, 128));

    PoliticsState pol;
    weekly_finance_pass(gangs, ents, nullptr, &pol, nullptr, nullptr);

    EXPECT_EQ(static_cast<long long>(gangs[0].cash), 900);
    EXPECT_EQ(static_cast<int>(gangs[0].ledger.pay_level), 2);
    EXPECT_EQ(static_cast<int>(ents.all()[0].loyalty), 128);
    EXPECT_EQ(static_cast<long long>(gangs[1].cash), 10);   // paid 50
    EXPECT_EQ(static_cast<int>(gangs[1].ledger.pay_level), 1);
    EXPECT_EQ(static_cast<int>(ents.all()[1].loyalty), 112);  // -16
    EXPECT_EQ(static_cast<long long>(gangs[2].cash), 10);   // paid nothing
    EXPECT_EQ(static_cast<int>(gangs[2].ledger.pay_level), 0);
    EXPECT_EQ(static_cast<int>(ents.all()[2].loyalty), 80);   // -48
    // (0x6D3E70 vt+0x6C toward the OWN gang): full 128, half +8,
    // none +32; other gangs' channels untouched.
    EXPECT_EQ(static_cast<int>(ents.all()[0].attitude_hostility[0]), 128);
    EXPECT_EQ(static_cast<int>(ents.all()[1].attitude_hostility[1]), 136);
    EXPECT_EQ(static_cast<int>(ents.all()[2].attitude_hostility[2]), 160);
    EXPECT_EQ(static_cast<int>(ents.all()[2].attitude_hostility[0]), 128);
}

// The greed gate is hostility - fear > 64 on the member's own
// pair (0x48E140), never loyalty: a fully loyal member at the neutral pair
// banks the whole till even after a short week; at h - f = 65 he skims
// till * ((65 + 256) >> 1) >> 8.
GOC_TEST(ownership_finance_skim_gate_reads_attitude_pair_econ6) {
    using namespace goc::core;
    std::vector<GangDef> gangs(1);
    gangs[0].active = true;
    gangs[0].cash = 0;
    gangs[0].ledger.pay_level = 1;
    EntityStore ents;
    Entity m;
    m.kind = EntityKind::Person;
    m.raw_tag = 29;
    m.gang = 0;
    m.wage = 60000;
    // Re-pin: underpaid is the member's own +0x7E <
    // +0x9A (0x4C3AA0 / 0x48E140), no longer the gang pay-ladder proxy.
    m.wage_demand = 60001;
    m.loyalty = 255;
    m.till = 1000;
    ents.add(m);
    PoliticsState pol;
    weekly_finance_pass(gangs, ents, nullptr, &pol, nullptr, nullptr);
    EXPECT_EQ(ents.all()[0].skim_kept, 0);
    auto& e = ents.all_mutable()[0];
    e.attitude_hostility[0] = 193;
    e.attitude_fear[0] = 128;   // Block 65
    e.till = 1000;
    weekly_finance_pass(gangs, ents, nullptr, &pol, nullptr, nullptr);
    EXPECT_EQ(ents.all()[0].skim_kept, 1000 * 160 >> 8);   // 625
}

// ---- remit greed skim: the +0x13C box is WEEK-SCOPED ---------------
// Retail's remit prolog zeroes the staging boxes on EVERY weekly call
// (0x48E140 @0x48E271/76 — addendum): skim_kept holds this
// week's pocketed skim only. An underpaid week writes it; the NEXT weekly
// pass resets it even when nothing is carried — no lifetime accumulation.
GOC_TEST(ownership_finance_skim_box_week_scoped) {
    using namespace goc::core;
    std::vector<GangDef> gangs(1);
    gangs[0].active = true;
    gangs[0].cash = 0;                 // stays broke -> stays underpaid
    gangs[0].ledger.pay_level = 1;     // LAST week was short: greed gate open
    EntityStore ents;
    Entity m;
    m.kind = EntityKind::Person;
    m.raw_tag = 29;
    m.gang = 0;
    m.wage = 60000;                    // unpayable bill keeps pay_level short
    m.wage_demand = 60001;             // Re-pin: +0x7E < +0x9A
    // Re-pin: the gate reads the real pair (h - f = 127 > 64), not
    // the retired loyalty - 128 proxy.
    m.attitude_hostility[0] = 255;
    m.attitude_fear[0] = 128;
    m.till = 1000;
    ents.add(m);

    PoliticsState pol;
    weekly_finance_pass(gangs, ents, nullptr, &pol, nullptr, nullptr);
    // Week 1: f = (127+256)>>1 = 191; skim = 1000*191>>8 = 746.
    EXPECT_EQ(ents.all()[0].skim_kept, 746);

    // Week 2: no till carried. Retail's prolog zero must reset the box
    // (the old accumulate-for-life model kept 746 here).
    weekly_finance_pass(gangs, ents, nullptr, &pol, nullptr, nullptr);
    EXPECT_EQ(ents.all()[0].skim_kept, 0);
}

// ---- depot: price bands + liquidation ---------------------------------------

GOC_TEST(ownership_depot_price_bands_and_sale) {
    using namespace goc::core;
    // The 8 volume bands (Export Ratio table compiled into 0x41E260).
    EXPECT_EQ(depot_sale_price_band(0), 90);
    EXPECT_EQ(depot_sale_price_band(700), 90);
    EXPECT_EQ(depot_sale_price_band(701), 85);
    EXPECT_EQ(depot_sale_price_band(1500), 85);
    EXPECT_EQ(depot_sale_price_band(2300), 80);
    EXPECT_EQ(depot_sale_price_band(3100), 75);
    EXPECT_EQ(depot_sale_price_band(3900), 70);
    EXPECT_EQ(depot_sale_price_band(4700), 65);
    EXPECT_EQ(depot_sale_price_band(5500), 60);
    EXPECT_EQ(depot_sale_price_band(5501), 50);

    // Liquidation: aged pools promote to for-sale and sell at the banded
    // prices: cash = P(liq)·liq/100 + P(stl)·stl/50 + P(cft)·cft/10.
    std::vector<GangDef> gangs(1);
    gangs[0].active = true;
    gangs[0].cash = 0;
    gangs[0].depot.aged = {600, 200, 100};
    std::vector<long> net(1, 0);
    weekly_depot_pass(gangs, nullptr, nullptr, &net);
    const long long expect = 90LL * (600 / 100) + 90LL * (200 / 50) +
                             90LL * (100 / 10);   // 540 + 360 + 900 = 1800
    EXPECT_EQ(static_cast<long long>(gangs[0].cash), expect);
    EXPECT_EQ(net[0], static_cast<long>(expect));
    EXPECT_EQ(static_cast<long long>(gangs[0].ledger.sales_income), expect);
    EXPECT_EQ(gangs[0].depot.for_sale[0], 0);   // sold pools cleared
}

GOC_TEST(ownership_depot_two_week_stage_chain) {
    using namespace goc::core;
    // Inbox goods need one week to become carry, a second week unplaced to
    // age out, then they hit the market — >= 2 weeks to find storage (§7.2).
    std::vector<GangDef> gangs(1);
    gangs[0].active = true;
    gangs[0].cash = 0;
    gangs[0].depot.inbox = {1000, 0, 0};
    weekly_depot_pass(gangs, nullptr, nullptr, nullptr);   // inbox -> carry -> aged
    EXPECT_EQ(static_cast<long long>(gangs[0].cash), 0);
    EXPECT_EQ(gangs[0].depot.aged[0], 1000);
    // aged -> sale: 1000 units sits in the 85 band (>700), 10 cases of 100.
    weekly_depot_pass(gangs, nullptr, nullptr, nullptr);
    EXPECT_EQ(static_cast<long long>(gangs[0].cash), 85LL * (1000 / 100));
}

// ---- works: order-build stanza + weekly treasury drain ----------------------

GOC_TEST(ownership_works_drain_and_completion) {
    using namespace goc::core;
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = scene1_world();
    EXPECT(w.has_value());
    if (!w) return;
    auto& cells = const_cast<CityGrid*>(w->grid())->cells_mutable();
    goc::core::Cell* master = nullptr;
    for (auto& c : cells)
        if (c.is_business() && c.master_col == 0xFFFF && c.master_row == 0xFFFF) {
            master = &c;
            break;
        }
    EXPECT(master != nullptr);
    if (!master) return;

    auto gangs = w->gangs();   // copy: run the pass standalone
    EXPECT(!gangs.empty());
    master->runner_gang = 0;
    master->works_weeks = 2;
    master->works_state = 4;
    master->works_funded = true;
    master->works_pool = 1000;
    const std::int64_t cash0 = gangs[0].cash;

    std::vector<long> net(gangs.size(), 0);
    CityGrid& grid = *const_cast<CityGrid*>(w->grid());
    weekly_works_pass(grid, gangs, &net);
    EXPECT_EQ(static_cast<long long>(gangs[0].cash), cash0 - 500);
    EXPECT_EQ(static_cast<long long>(gangs[0].ledger.setup_paid), 500);
    EXPECT_EQ(static_cast<int>(master->works_weeks), 1);
    weekly_works_pass(grid, gangs, &net);
    EXPECT_EQ(static_cast<long long>(gangs[0].cash), cash0 - 1000);
    EXPECT_EQ(static_cast<int>(master->works_weeks), 0);
    EXPECT_EQ(static_cast<int>(master->works_state), 0);   // completed
    EXPECT(!master->works_funded);
    EXPECT_EQ(net[0], -1000L);
}

// ---- warehouse weekly: income lane + crate installments (0x52D330) ----------
// Type-6 warehouse cells run their own weekly slot: a gang-run warehouse
// "goes through the model" (kind-152 legal result -> +0x4F0 + treasury,
// i16), a stationed runner fences the stored stolen/counterfeit while a
// tag-30 host takes the early-out (income 0, stocks kept, -runningCost),
// and a counting warehouse (shared +0x35/+0x6C slots) flushes its stock
// words to the depot inbox once and pays pool/count installments on the
// +0x504 lane until it goes operational.
GOC_TEST(ownership_warehouse_weekly_income_and_crate_installments) {
    using namespace goc::core;
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = scene1_world();
    EXPECT(w.has_value());
    if (!w) return;
    const Economy* eco = w->economy();
    EXPECT(eco != nullptr);
    if (!eco) return;
    auto& ents = const_cast<EntityStore&>(w->entities());
    auto& all = ents.all_mutable();

    // Fabricate two warehouses on free Lots (stock scenes bake type-6
    // stocks/pools zero, so the fixture drives every branch).
    Cell* a = nullptr;
    Cell* b = nullptr;
    for (auto& c : const_cast<CityGrid*>(w->grid())->cells_mutable()) {
        if (c.type != 1 || c.runner_gang >= 0 || c.premises) continue;
        if (c.master_col != 0xFFFF || c.master_row != 0xFFFF) continue;
        if (!a) { a = &c; continue; }
        b = &c;
        break;
    }
    EXPECT(a && b);
    if (!a || !b) return;
    std::size_t runner = SIZE_MAX;
    for (std::size_t i = 0; i < all.size() && runner == SIZE_MAX; ++i)
        if (all[i].kind == EntityKind::Person && all[i].alive) runner = i;
    EXPECT(runner != SIZE_MAX);
    if (runner == SIZE_MAX) return;
    // The 0x627A20 pct reads Organisation + Business (was the
    // stealth + intimidation proxy).
    all[runner].organisation = 63;    // manager pct 80 + 20*126/126 = 100
    all[runner].business = 63;

    // A: tag-30 style (gang-run, no runner) with stored goods.
    a->type = 6;
    a->runner_gang = 0;
    a->runner_entity = 0;
    a->biz_stock_liquor = 200;
    a->biz_stock_stolen = 100;
    a->biz_stock_cfeit = 50;
    // B: stationed runner, crate purchase counting 2 weeks, 1000 pool.
    b->type = 6;
    b->runner_gang = 0;
    b->runner_entity = static_cast<std::uint32_t>(runner) + 1;
    b->biz_stock_liquor = 300;
    b->biz_stock_stolen = 40;
    b->works_weeks = 2;
    b->works_pool = 1000;

    auto gangs = w->gangs();   // copy: run the pass standalone
    EXPECT(!gangs.empty());
    const std::int64_t cash0 = gangs[0].cash;
    const std::int32_t inbox0 = gangs[0].depot.inbox[0];
    const std::int32_t inbox1 = gangs[0].depot.inbox[1];

    // Expected week-1 numbers from the same evaluator inputs.
    const int wkind = static_cast<int>(eco->state().group_starts[4]);
    BusinessContext ca;
    ca.kind = wkind;
    ca.land_value = a->land_value;
    ca.scale = a->biz_size;
    ca.economy_strength = eco->state().strength_pct;
    const auto pa = static_cast<std::int16_t>(-eco->weekly_cost(ca));
    BusinessContext cb = ca;
    cb.land_value = b->land_value;
    cb.scale = b->biz_size;
    cb.manager_pct = 100;
    cb.stolen_stock = 40;
    const BusinessResult rb = eco->evaluate(cb);
    const auto pb = static_cast<std::int16_t>(rb.profit);

    std::vector<long> net(gangs.size(), 0);
    CityGrid& grid = *const_cast<CityGrid*>(w->grid());
    weekly_warehouse_pass(grid, gangs, ents, eco, &net);

    // A: early-out income (-cost), stocks untouched, nothing flushed.
    EXPECT_EQ(static_cast<int>(a->biz_stock_stolen), 100);
    EXPECT_EQ(static_cast<int>(a->biz_stock_cfeit), 50);
    // B: runner income with the stolen fencing, then the counting flush
    // moved the leftovers + liquor into the depot inbox.
    EXPECT_EQ(static_cast<int>(b->biz_stock_liquor), 0);
    EXPECT_EQ(static_cast<int>(b->biz_stock_stolen), 0);
    EXPECT_EQ(gangs[0].depot.inbox[0] - inbox0, 300);
    EXPECT_EQ(gangs[0].depot.inbox[1] - inbox1, rb.stolen_left);
    // Installment 1: 1000/2 = 500 on the protection lane.
    EXPECT_EQ(static_cast<long long>(gangs[0].ledger.protection_paid), 500);
    EXPECT_EQ(static_cast<int>(b->works_weeks), 1);
    EXPECT_EQ(static_cast<long long>(b->works_pool), 500);
    EXPECT(b->works_marked);
    // Ledger + treasury: both warehouse profits on the legal lane.
    EXPECT_EQ(static_cast<long long>(gangs[0].ledger.legal_income), pa + pb);
    EXPECT_EQ(static_cast<long long>(gangs[0].cash), cash0 + pa + pb - 500);
    EXPECT_EQ(net[0], static_cast<long>(pa + pb - 500));

    // Week 2: the remaining 500 pays out and the crate count completes.
    weekly_warehouse_pass(grid, gangs, ents, eco, &net);
    EXPECT_EQ(static_cast<long long>(gangs[0].ledger.protection_paid), 1000);
    EXPECT_EQ(static_cast<int>(b->works_weeks), 0);
    EXPECT_EQ(static_cast<long long>(b->works_pool), 0);
    EXPECT(!b->works_marked);   // operational again
    EXPECT_EQ(static_cast<int>(b->works_state), 0);
    std::printf("  warehouse: pa %d pb %d stolen_left %d prot_paid %lld\n",
                static_cast<int>(pa), static_cast<int>(pb), rb.stolen_left,
                static_cast<long long>(gangs[0].ledger.protection_paid));

    // W20-3 (Q2 settled-static): GUN crates — content byte 4 in
    // the cell's +0x38&7 state slot — route their installments to the
    // +0x508 SETUP ledger ("+0x508 = business-setup installments + GUN
    // crate installments"); everything else keeps +0x504 (pinned above).
    const std::int64_t setup0 = gangs[0].ledger.setup_paid;
    b->works_weeks = 2;
    b->works_pool = 800;
    b->works_state = 4;   // content: guns
    weekly_warehouse_pass(grid, gangs, ents, eco, &net);
    EXPECT_EQ(static_cast<long long>(gangs[0].ledger.setup_paid - setup0), 400);
    EXPECT_EQ(static_cast<long long>(gangs[0].ledger.protection_paid), 1000);
    weekly_warehouse_pass(grid, gangs, ents, eco, &net);
    EXPECT_EQ(static_cast<long long>(gangs[0].ledger.setup_paid - setup0), 800);
    EXPECT_EQ(static_cast<int>(b->works_state), 0);   // operational clear
    std::printf("  gun crates: setup_paid +%lld (protection unchanged)\n",
                static_cast<long long>(gangs[0].ledger.setup_paid - setup0));
}

// ---- extortion shakedown: demand + backlog, NOT the whole till --------------
// Person_ExtortBusinessAtTile 0x4DD9C0 lines 121-124 via BusinessCell_
// TakeMoney 0x626EE0: mode 1 takes the just-stamped demand word (a till
// short of the demand books it into the BACKLOG instead and pays nothing),
// mode 2 takes the backlog when the remaining till still covers it in full.
// Money beyond demand+backlog stays with the shopkeeper.
// Fail-roll crimes file only when the occupier channel runs > 200 (8.3).
GOC_TEST(ownership_extort_takes_demand_plus_backlog_only) {
    using namespace goc::core;
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = scene1_world();
    EXPECT(w.has_value());
    if (!w) return;
    auto& all = const_cast<EntityStore&>(w->entities()).all_mutable();
    std::size_t thug = SIZE_MAX;
    for (std::size_t i = 0; i < all.size() && thug == SIZE_MAX; ++i)
        if (all[i].kind == EntityKind::Person && all[i].alive &&
            all[i].gang >= 0 && all[i].raw_tag >= 27 && all[i].raw_tag <= 29)
            thug = i;
    EXPECT(thug != SIZE_MAX);
    if (thug == SIZE_MAX) return;
    const int g = all[thug].gang;
    all[thug].till = 0;

    const auto& recs = w->econ_state()->records;
    auto& grid = const_cast<CityGrid*>(w->grid())->cells_mutable();
    auto& mv = w->movement();
    // Extortable civilian masters with a protection record, spread out.
    std::vector<Cell*> targets;
    for (auto& c : grid) {
        if (!c.is_business() || c.biz_kind == 0x80) continue;
        if (c.master_col != 0xFFFF || c.master_row != 0xFFFF) continue;
        if (c.runner_gang >= 0 || c.racket_gang >= 0 || !c.occupied) continue;
        if (static_cast<std::size_t>(c.biz_kind) >= recs.size() ||
            recs[c.biz_kind].protection <= 0)
            continue;
        targets.push_back(&c);
        if (targets.size() >= 4) break;
    }
    EXPECT(targets.size() >= 4u);
    if (targets.size() < 4u) return;

    const auto park_near = [&](Cell* c) {
        for (int r = 1; r <= 5; ++r)
            for (int dy = -r; dy <= r; ++dy)
                for (int dx = -r; dx <= r; ++dx) {
                    if (std::max(std::abs(dx), std::abs(dy)) != r) continue;
                    if (!mv.walkable(c->fine_col + dx, c->fine_row + dy))
                        continue;
                    all[thug].fine_col =
                        static_cast<std::uint16_t>(c->fine_col + dx);
                    all[thug].fine_row =
                        static_cast<std::uint16_t>(c->fine_row + dy);
                    return true;
                }
        return false;
    };
    const auto extort = [&](Cell* c) {
        Order o;
        o.kind = OrderKind::ExtortBusiness;
        o.dest_col = c->fine_col;
        o.dest_row = c->fine_row;
        w->orders().clear(thug);
        w->orders().assign(thug, o);
        // Re-pin: the order's end hands the take to the crew
        // head's +0x180 box (0x495770); fold it back onto the carrier so the
        // pins below keep reading the extortion arithmetic.
        const std::uint32_t h1 = goc::core::crew_head_of(
            all, static_cast<std::uint32_t>(thug) + 1);
        const std::int32_t box0 = h1 ? all[h1 - 1].team_box : 0;
        for (int t = 0; t < 3000 && w->orders().queue(thug)->has_current(); ++t)
            w->debug_run_ticks(1);
        if (h1) {
            all[thug].till += all[h1 - 1].team_box - box0;
            all[h1 - 1].team_box = box0;
        }
    };
    const auto demand_of = [&](const Cell* c) {
        const auto* tiers =
            w->grid()->block_prot_levels(c->fine_col / 5u, c->fine_row / 5u);
        const int tier =
            (tiers && (*tiers)[static_cast<std::size_t>(g)] > 0)
                ? (*tiers)[static_cast<std::size_t>(g)]
                : 2;
        return recs[c->biz_kind].protection * tier / 2;
    };

    // A) Rich till: take = demand + backlog, the rest stays in the till.
    Cell* a = targets[0];
    const int demand_a = demand_of(a);
    a->biz_prot_demand = 0;
    a->biz_till = demand_a + 340;
    a->biz_backlog = 40;
    a->occ_fear[g] = 255;         // resistance 50 << intimidation + 108
    a->occ_hostility[g] = 100;
    EXPECT(park_near(a));
    extort(a);
    std::printf("  A: demand %d till %d carry %d backlog %d\n", demand_a,
                a->biz_till, all[thug].till, a->biz_backlog);
    EXPECT_EQ(static_cast<int>(a->racket_gang), g);
    EXPECT_EQ(static_cast<long long>(a->biz_prot_demand), demand_a);
    EXPECT_EQ(all[thug].till, demand_a + 40);    // NOT the whole till
    EXPECT_EQ(a->biz_till, 300);                 // 340 - the 40 backlog
    EXPECT_EQ(static_cast<int>(a->biz_backlog), 0);

    // B) Short till: nothing collected, the demand books into the backlog.
    Cell* b = targets[1];
    const int demand_b = demand_of(b);
    b->biz_prot_demand = 0;
    b->biz_till = demand_b > 0 ? demand_b - 1 : 0;
    b->biz_backlog = 7;
    b->occ_fear[g] = 255;
    b->occ_hostility[g] = 100;
    const std::int32_t carry0 = all[thug].till;
    EXPECT(park_near(b));
    extort(b);
    EXPECT_EQ(static_cast<int>(b->racket_gang), g);   // racket still won
    EXPECT_EQ(all[thug].till, carry0);                // but nothing to take
    EXPECT_EQ(b->biz_till, demand_b > 0 ? demand_b - 1 : 0);
    EXPECT_EQ(static_cast<int>(b->biz_backlog), 7 + demand_b);

    // Count only extortion filings (unrelated street crimes may tick in).
    const auto extort_crimes = [&]() {
        std::size_t n = 0;
        for (const auto& ev : w->justice().crimes())
            if (ev.order_type ==
                static_cast<std::uint8_t>(OrderKind::ExtortBusiness))
                ++n;
        return n;
    };

    // C) Failed roll, hot occupier (> 200): the crime files.
    all[thug].intimidation = 20;   // resistance 255 / 218 >= 128 fails
    Cell* c1 = targets[2];
    c1->occ_fear[g] = 0;
    c1->occ_hostility[g] = 255;
    const std::size_t crimes0 = extort_crimes();
    EXPECT(park_near(c1));
    extort(c1);
    EXPECT(c1->racket_gang != g);
    EXPECT_EQ(extort_crimes(), crimes0 + 1);

    // D) Failed roll, cool occupier (<= 200): no crime (8.3 gate).
    Cell* d = targets[3];
    d->occ_fear[g] = 0;
    d->occ_hostility[g] = 180;
    const std::size_t crimes1 = extort_crimes();
    EXPECT(park_near(d));
    extort(d);
    EXPECT(d->racket_gang != g);
    EXPECT_EQ(extort_crimes(), crimes1);
}

// ---- the stock racket links (section 12 step 1) -----
// Oracle rows from `python --rackets` over the
// STOCK install (2026-11-02; every scene walks 25/25 cursor-exact): the
// type-1..10 cell count, the step-1 cursor, the OptId #2 census per gang and
// a SHA-256 over the canonical "col,row,gang\n" lines in slot-walk order.
// The probe's transpose proof rides along: in SLOT order every placed
// OptId #1 occupier sits on its own cell (Scene1 1510/1510; DISK order: 294).
namespace {
struct RacketOracle {
    int scene;
    std::size_t cells, cursor, links;
    int per_gang[4];
    const char* sha256;
};
const RacketOracle kRacketOracle[] = {
    {1, 5745, 53780, 434, {33, 147, 122, 132},
     "d81a35401ce551cf39f76836128c2a883c601d9bce5d5e6af16f86f986e06229"},
    {2, 4473, 40904, 300, {97, 64, 44, 95},
     "ce9898894ebb44bf67f5c9b4a8f5c540528241dfec424e1f65a9a0592dc508cf"},
    {3, 7539, 67448, 103, {15, 26, 32, 30},
     "7497bd055812af952c0d22c7d080a11e00b50eaf5b3d0ff2adadd0d3c98e08ac"},
    {4, 4343, 37460, 8, {2, 2, 2, 2},
     "52b256ae171b010d5c2293db8df5f913d08c9e4342d3d57b65720f48215da099"},
    {5, 6219, 56700, 189, {17, 17, 68, 87},
     "02b62bc24be109d03753c013c3eef477c03b39a8e88f8603b56e128aae194e57"},
    {6, 5206, 45236, 165, {79, 30, 33, 23},
     "c95c010a144d8c742d8e9bd4d6edf9c89908da7deaf176ee4368ee91c86f12c7"},
    {7, 5956, 54204, 8, {2, 2, 2, 2},
     "d162581c4e77582b2dd05eb8265599893ed39fe063416f56091fbe2ce210c9cb"},
    {8, 5358, 48624, 295, {56, 68, 109, 62},
     "74fb9e6996822dd244e74b74fb38b12faf78aebf287f33d179ba372c614a0f1a"},
    {9, 5949, 53412, 56, {10, 21, 5, 20},
     "2bf3263be23f36961fc6734138fb4dfb1d30863d0dd7e5a9acf1d2b5297a3e5f"},
    {10, 7236, 67636, 536, {19, 494, 13, 10},
     "2d283c421437b46fb0b97e45200af505fed2fff4914c620e6824300306530ba7"},
};

std::optional<std::vector<goc::data::Section>> scene_sections(int n,
                                                              bool* stock) {
    const fs::path p = fs::path(GOC_GAME_ROOT) / "Scenarios" /
                       ("Scene" + std::to_string(n) + ".dat");
    std::ifstream f(p, std::ios::binary);
    if (!f) return std::nullopt;
    Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    *stock = goctest::scene_is_stock(p.filename().string().c_str(), raw);
    std::vector<goc::data::Section> secs;
    if (!goc::data::parse_sections(goc::data::decompress(raw), secs))
        return std::nullopt;
    return secs;
}
}  // namespace

GOC_TEST(ownership_flow2_section12_racket_links_oracle) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    for (const RacketOracle& o : kRacketOracle) {
        bool stock = false;
        auto secs = scene_sections(o.scene, &stock);
        EXPECT(secs.has_value());
        if (!secs) continue;
        EXPECT(stock);
        if (!stock) continue;
        const goc::data::Section* s2 = nullptr;
        for (const auto& s : *secs)
            if (s.id == 2) s2 = &s;
        if (!s2) { EXPECT(s2 != nullptr); continue; }
        std::uint32_t w = 0, h = 0;
        std::memcpy(&w, s2->data.data() + 8, 4);
        std::memcpy(&h, s2->data.data() + 12, 4);
        const goc::data::ScenarioContent content =
            goc::data::parse_scenario_content(*secs, w, h, false);
        const goc::data::Section12Cells& cl = content.extras.cell_links;
        const goc::data::GangSections& gd = content.extras.gang_detail;
        EXPECT(cl.ok);
        EXPECT(gd.ok);
        if (!cl.ok || !gd.ok) continue;
        EXPECT_EQ(cl.links.size(), o.cells);
        EXPECT_EQ(cl.cursor, o.cursor);
        // Each gang's +248 byte is its section index (0x61FCA0's g).
        std::unordered_map<std::uint32_t, int> gang_of;
        for (int g = 0; g < 4; ++g) {
            EXPECT_EQ(static_cast<int>(gd.gangs[static_cast<std::size_t>(g)]
                                           .gang_index),
                      g);
            gang_of[gd.gangs[static_cast<std::size_t>(g)].boss.id] = g;
        }
        std::unordered_map<std::uint32_t, std::uint32_t> occ_at;
        for (const auto& m : content.occupiers)
            occ_at[m.id] = (static_cast<std::uint32_t>(m.fine_col) << 16) |
                           m.fine_row;
        std::string lines;
        std::size_t links = 0, unresolved = 0, occ_matched = 0, occ_own = 0;
        std::size_t bad_type = 0;
        int per_gang[4] = {0, 0, 0, 0};
        for (const auto& l : cl.links) {
            if (l.type < 1 || l.type > 10) ++bad_type;
            if (l.has_occupier) {
                const auto it = occ_at.find(l.occupier_id);
                if (it != occ_at.end()) {
                    ++occ_matched;
                    occ_own += it->second ==
                               ((static_cast<std::uint32_t>(l.fine_col) << 16) |
                                l.fine_row);
                }
            }
            if (!l.has_racket) continue;
            ++links;
            const auto it = gang_of.find(l.racket_id);
            if (it == gang_of.end()) { ++unresolved; continue; }
            ++per_gang[it->second];
            lines += std::to_string(l.fine_col) + "," +
                     std::to_string(l.fine_row) + "," +
                     std::to_string(it->second) + "\n";
        }
        std::printf("  Scene%d: cells %zu cursor %zu rackets %zu [%d %d %d %d]"
                    " occupiers on own cell %zu/%zu\n",
                    o.scene, cl.links.size(), cl.cursor, links, per_gang[0],
                    per_gang[1], per_gang[2], per_gang[3], occ_own, occ_matched);
        EXPECT_EQ(bad_type, 0u);
        EXPECT_EQ(links, o.links);
        EXPECT_EQ(unresolved, 0u);
        for (int g = 0; g < 4; ++g) EXPECT_EQ(per_gang[g], o.per_gang[g]);
        EXPECT_EQ(goctest::sha256_hex(std::vector<std::uint8_t>(lines.begin(),
                                                                lines.end())),
                  std::string(o.sha256));
        // The transpose proof: slot order puts every occupier on its cell.
        EXPECT(occ_matched > 500u);
        EXPECT_EQ(occ_own, occ_matched);
    }
    // Degraded input never throws: a truncated stream / empty s2 -> !ok.
    bool stock = false;
    auto secs = scene_sections(1, &stock);
    if (secs) {
        Bytes s2, s12;
        for (const auto& s : *secs) {
            if (s.id == 2) s2 = s.data;
            if (s.id == 12) s12 = s.data;
        }
        s12.resize(1000);
        EXPECT(!goc::data::parse_section12_cells(s12, s2).ok);
        EXPECT(!goc::data::parse_section12_cells(s12, Bytes(12, 0)).ok);
    }
}

// The World binds the stock links at load: cell+0x30 -> racket_gang
// on every type-1..10 master (business masters AND each gang's type-2 HQ
// premises), level = the racket gang's block tier byte (block+0x79+g, 2 on
// every stock block), the racket gang's knownness bit on the cell itself,
// and — a direct stream write, no Cell_SetOccupier install — NO 0x5260EA
// block-centre reveal. GOCS v28 carries the off-master cells; a v27 image
// (written before the stock links existed) loads with them undone.
GOC_TEST(ownership_flow2_stock_rackets_bound_at_load) {
    using namespace goc::core;
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = scene1_world();
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    const CityGrid& grid = *w->grid();
    int per_gang[4] = {0, 0, 0, 0};
    int biz_masters = 0, premises = 0, bad_level = 0, unknown = 0;
    int centre_leaks = 0;
    const auto own_site = [&](const Cell& c, int g) {
        return c.type == 6 || c.type == 7 || c.type == 8 ||
               c.racket_gang == g || c.runner_gang == g ||
               (c.premises && c.premises->owner_gang == g);
    };
    for (const Cell& c : grid.cells()) {
        if (c.racket_gang < 0) continue;
        const int g = c.racket_gang;
        EXPECT(g <= 3);
        if (g > 3) continue;
        ++per_gang[g];
        if (c.is_business() && c.master_col == 0xFFFF) ++biz_masters;
        if (c.premises) {
            ++premises;
            EXPECT_EQ(static_cast<int>(c.premises->owner_gang), g);   // its HQ
        }
        const auto* tiers = grid.block_prot_levels(c.fine_col / 5u,
                                                   c.fine_row / 5u);
        if (!tiers || c.racket_level != (*tiers)[static_cast<std::size_t>(g)] ||
            c.racket_level != 2)
            ++bad_level;
        if (!c.known_to(g)) ++unknown;
        const Cell* centre = grid.at((c.fine_col / 5u) * 5u + 2u,
                                     (c.fine_row / 5u) * 5u + 2u);
        if (centre && centre->known_to(g) && !own_site(*centre, g))
            ++centre_leaks;
    }
    std::printf("  Scene1 bound: [%d %d %d %d] biz masters %d premises %d"
                " centre leaks %d\n",
                per_gang[0], per_gang[1], per_gang[2], per_gang[3], biz_masters,
                premises, centre_leaks);
    EXPECT_EQ(per_gang[0], 33);
    EXPECT_EQ(per_gang[1], 147);
    EXPECT_EQ(per_gang[2], 122);
    EXPECT_EQ(per_gang[3], 132);
    EXPECT_EQ(biz_masters, 430);     // type 3 x422 + type 9 x8
    EXPECT_EQ(premises, 4);          // every gang's own HQ office
    EXPECT_EQ(bad_level, 0);
    EXPECT_EQ(unknown, 0);
    EXPECT_EQ(centre_leaks, 0);

    // GOCS v28: an off-master racket the session cleared stays cleared, the
    // other HQ links stay bound; a v27 rebuild of the same image undoes the
    // scene's off-master stock links (no pre-v28 binary bound one).
    auto& cells = const_cast<CityGrid&>(grid).cells_mutable();
    Cell* hq0 = nullptr;
    int hq_left = 0;
    for (Cell& c : cells)
        if (c.premises && c.racket_gang >= 0) {
            if (!hq0) hq0 = &c; else ++hq_left;
        }
    EXPECT(hq0 != nullptr);
    if (!hq0) return;
    const std::uint16_t hc = hq0->fine_col, hr = hq0->fine_row;
    hq0->racket_gang = -1;
    hq0->racket_level = 0;
    const std::string path = goctest::temp_fixture("goc_flow2_rackets");
    EXPECT(save_world_state(*w, "Scene1", path));
    const auto count_offmaster = [](const World& ww) {
        int n = 0;
        for (const Cell& c : ww.grid()->cells())
            if (c.racket_gang >= 0 &&
                !(c.is_business() && c.master_col == 0xFFFF))
                ++n;
        return n;
    };
    {
        auto w2 = scene1_world();
        EXPECT(w2.has_value());
        if (!w2) return;
        EXPECT_EQ(count_offmaster(*w2), 4);   // the fresh scene rebinds all 4
        EXPECT(load_world_state(*w2, "Scene1", path));
        EXPECT_EQ(w2->grid()->at(hc, hr)->racket_gang, -1);
        EXPECT_EQ(count_offmaster(*w2), hq_left);
        int masters = 0;
        for (const Cell& c : w2->grid()->cells())
            if (c.racket_gang >= 0 && c.is_business() && c.master_col == 0xFFFF)
                ++masters;
        EXPECT_EQ(masters, 430);
    }
    {
        std::ifstream f(path, std::ios::binary);
        Bytes img{std::istreambuf_iterator<char>(f),
                  std::istreambuf_iterator<char>()};
        f.close();
        // The whole v28 tail: (a) the off-master rackets + (b) the
        // HoF high-water fields (4 x 5 i32) + (c) the paper state
        // (32 + the lead's two strings).
        const std::size_t v28 = 4 + 6 * static_cast<std::size_t>(hq_left) +
                                80 + 32 + w->news_lead().headline.size() +
                                w->news_lead().subline.size();
        EXPECT(img.size() > v28 + 12);
        img.resize(img.size() - v28);
        EXPECT(goctest::downgrade_gocs_image(img, 27));
        const std::string path27 = goctest::temp_fixture("goc_flow2_rackets27");
        {
            std::ofstream out(path27, std::ios::binary);
            out.write(reinterpret_cast<const char*>(img.data()),
                      static_cast<std::streamsize>(img.size()));
        }
        auto w3 = scene1_world();
        EXPECT(w3.has_value());
        if (w3) {
            EXPECT(load_world_state(*w3, "Scene1", path27));
            EXPECT_EQ(count_offmaster(*w3), 0);
        }
        fs::remove(path27);
    }
    fs::remove(path);
}

// ---- the HOODREC Business / Organisation bytes --------------------
// The section-15 HOODREC walk reads the ten-byte skill array +0xAC..+0xB5
// (slot 3 Business +0xAF, slot 9 Organisation +0xB5),
// and 0x627A20 prices the legal runner with v9 = 20*(occ[181]+occ[175])/126
// + 80 - Organisation + Business, not the stealth + intimidation proxy the
// recode used. Pins: Scene1's authored gang persons carry the bytes; the
// value probe (sale_value_at, the same pct as the money tick) moves with
// Organisation + Business and ignores stealth / intimidation.
GOC_TEST(ownership_econ12_runner_pct_reads_business_organisation) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = scene1_world();
    EXPECT(w.has_value());
    if (!w) return;
    auto& all =
        const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();
    int authored = 0, gang_persons = 0;
    for (const auto& e : all) {
        if (e.kind != goc::core::EntityKind::Person || e.gang < 0) continue;
        if (e.raw_tag != 28 && e.raw_tag != 29 && e.raw_tag != 31) continue;
        ++gang_persons;
        if (e.business != 128 || e.organisation != 128) ++authored;
    }
    std::printf("  Scene1 gang persons %d, with authored bus/org bytes %d\n",
                gang_persons, authored);
    EXPECT(gang_persons > 0);
    EXPECT(authored > 0);

    auto& cells =
        const_cast<goc::core::CityGrid*>(w->grid())->cells_mutable();
    goc::core::Cell* biz = nullptr;
    for (auto& c : cells)
        if (c.is_business() && c.master_col == 0xFFFF &&
            c.master_row == 0xFFFF && c.runner_gang < 0 &&
            c.runner_entity == 0 && c.works_state == 0) {
            biz = &c;
            break;
        }
    EXPECT(biz != nullptr);
    if (!biz) return;
    std::size_t r = SIZE_MAX;
    for (std::size_t i = 0; i < all.size() && r == SIZE_MAX; ++i)
        if (all[i].kind == goc::core::EntityKind::Person && all[i].alive &&
            all[i].gang == 0)
            r = i;
    EXPECT(r != SIZE_MAX);
    if (r == SIZE_MAX) return;
    biz->runner_gang = 0;
    biz->runner_entity = static_cast<std::uint32_t>(r) + 1;
    const auto value = [&](int org, int bus, int st, int in) {
        all[r].organisation = static_cast<std::uint8_t>(org);
        all[r].business = static_cast<std::uint8_t>(bus);
        all[r].stealth = static_cast<std::uint8_t>(st);
        all[r].intimidation = static_cast<std::uint8_t>(in);
        return w->sale_value_at(biz->fine_col, biz->fine_row);
    };
    const int v100 = value(63, 63, 0, 0);       // pct 80 + 20*126/126 = 100
    EXPECT_EQ(value(63, 63, 255, 255), v100);    // the proxy pair is inert
    const int v80 = value(0, 0, 255, 255);       // pct 80
    std::printf("  value at pct 100 $%d, at pct 80 $%d\n", v100, v80);
    EXPECT(v80 != v100);
    EXPECT_EQ(value(126, 0, 0, 0), v100);        // either byte counts
}

// GOCS v34 (a) carries a hired member's Business / Organisation bytes. (lane
// S35): the pool's roll of the pair is retired; the man hired through the register
// carries bytes set by hand.
GOC_TEST(ownership_econ12_hire_carries_business_organisation_v34) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = scene1_world();
    EXPECT(w.has_value());
    if (!w) return;
    const std::size_t before = w->entities().size();
    const std::size_t man = goctest::hire_test_man(*w, 29);
    EXPECT(man != SIZE_MAX);
    if (man == SIZE_MAX) return;
    {
        auto& mall = const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();
        mall[man].business = 37;
        mall[man].organisation = 211;
    }
    EXPECT_EQ(w->entities().size(), before + 1);
    const auto& hired = w->entities().all().back();
    EXPECT_EQ(static_cast<int>(hired.business), 37);
    EXPECT_EQ(static_cast<int>(hired.organisation), 211);
    const std::string path =
        (fs::temp_directory_path() / "goc_econ12_v34.sav").string();
    EXPECT(goc::core::save_world_state(*w, "Scene1", path));
    auto w2 = scene1_world();
    EXPECT(w2.has_value());
    if (w2) {
        EXPECT(goc::core::load_world_state(*w2, "Scene1", path));
        EXPECT_EQ(w2->entities().size(), before + 1);
        const auto& back = w2->entities().all().back();
        EXPECT_EQ(static_cast<int>(back.business), 37);
        EXPECT_EQ(static_cast<int>(back.organisation), 211);
    }
    fs::remove(path);
}
// ---- front-hosted premises price the front's staff -----------------
// 0x6ED5C0: a premises whose occupant is the tag-28 front takes skill
// 50*(org+bus)/126 + 80 and adds the front's wage word +0x7E (i16) as the
// takings (except Press / Still / Office); without the front: skill 100,
// takings 0 (and the hq_hosted guard zeroes the income). Was: skill fixed
// 100, takings 0 even with a front.
GOC_TEST(ownership_econ11_front_hosted_premises_skill_and_takings) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = scene1_world();
    EXPECT(w.has_value());
    if (!w || !w->economy()) return;
    auto& cells =
        const_cast<goc::core::CityGrid*>(w->grid())->cells_mutable();
    goc::core::Cell* host = nullptr;
    for (auto& c : cells)
        if (c.premises && c.master_col == 0xFFFF && c.master_row == 0xFFFF) {
            host = &c;
            break;
        }
    EXPECT(host != nullptr);
    if (!host) return;
    auto& all =
        const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();
    std::size_t f = SIZE_MAX;
    for (std::size_t i = 0; i < all.size() && f == SIZE_MAX; ++i)
        if (all[i].kind == goc::core::EntityKind::Person && all[i].alive &&
            all[i].gang == 0)
            f = i;
    EXPECT(f != SIZE_MAX);
    if (f == SIZE_MAX) return;
    auto& pr = *host->premises;
    pr.ill_type = 5;            // takings apply (not Press / Still / Office)
    pr.status = 0;
    pr.count = 0;
    pr.owner_gang = 0;
    host->runner_entity = static_cast<std::uint32_t>(f) + 1;
    all[f].organisation = 100;
    all[f].business = 89;       // 50*189/126 + 80 = 155
    all[f].wage = 0xFFF0;       // i16 -16: the word is read signed
    goc::core::IllegalContext ic;
    ic.type = 5;
    ic.land_value = host->land_value;
    ic.size = pr.size;
    ic.skill = 155;
    ic.takings = -16;
    ic.front_owner = 0;
    const int want = w->economy()->illegal_income(ic);
    w->debug_run_premises_cell(*host);
    std::printf("  front-hosted premises income %d (skill 155, takings -16)\n",
                static_cast<int>(pr.income));
    EXPECT_EQ(static_cast<int>(pr.income), want);
    ic.skill = 100;
    ic.takings = 0;
    EXPECT(want != w->economy()->illegal_income(ic));   // the old inputs
}
// ---- the ownership census feeds the Market Share factor ------------
// 0x669390 (0x65FA00 step 29) zeroes every record's per-gang owned word and
// recounts the gang-hosted masters (occupier = the GangCommand or a tag-28
// member); 0x627C50 prices a tag-28 / tag-30 host at MS[owned-1] (clamped).
// Was: owner_slot never set (100% for every gang) and the counts frozen at
// the authored values.
GOC_TEST(ownership_econ1_census_and_market_share_factor) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = scene1_world();
    EXPECT(w.has_value());
    if (!w || !w->economy() || !w->econ_state()) return;
    auto& cells =
        const_cast<goc::core::CityGrid*>(w->grid())->cells_mutable();
    // Hand gang 2 three civilian masters of one kind.
    int kind = -1;
    std::vector<goc::core::Cell*> mine;
    for (auto& c : cells) {
        if (!c.is_business() || c.master_col != 0xFFFF ||
            c.master_row != 0xFFFF || c.runner_gang >= 0 || c.runner_entity)
            continue;
        if (kind < 0) kind = c.biz_kind;
        if (c.biz_kind != kind) continue;
        mine.push_back(&c);
        if (mine.size() == 3) break;
    }
    EXPECT_EQ(mine.size(), 3u);
    if (mine.size() != 3) return;
    for (auto* c : mine) c->runner_gang = 2;
    const auto count_hosted = [&](int g, int k) {
        int n = 0;
        for (const auto& c : cells)
            if (c.is_business() && c.master_col == 0xFFFF &&
                c.master_row == 0xFFFF && c.biz_kind == k &&
                w->debug_cell_host_gang(c) == g)
                ++n;
        return n;
    };
    w->debug_run_ownership_census();
    const auto& rec = w->econ_state()->records[static_cast<std::size_t>(kind)];
    std::printf("  kind %d owned per gang %u/%u/%u/%u\n", kind,
                rec.owned_per_gang[0], rec.owned_per_gang[1],
                rec.owned_per_gang[2], rec.owned_per_gang[3]);
    for (int g = 0; g < 4; ++g)
        EXPECT_EQ(static_cast<int>(rec.owned_per_gang[static_cast<std::size_t>(g)]),
                  count_hosted(g, kind));
    EXPECT(rec.owned_per_gang[2] >= 3);
    // The factor: gang 2's bill is MS[owned-1] of the plain bill.
    goc::core::BusinessContext ctx;
    ctx.kind = kind;
    ctx.land_value = mine[0]->land_value;
    ctx.scale = mine[0]->biz_size;
    const int plain = w->economy()->weekly_cost(ctx);
    ctx.owner_slot = 2;
    const int priced = w->economy()->weekly_cost(ctx);
    const int ms = w->econ_state()->market_factor(rec.owned_per_gang[2]);
    std::printf("  bill plain $%d, gang 2 at MS %d%% $%d\n", plain, ms, priced);
    EXPECT(ms < 100);
    EXPECT(priced < plain);
    // The value probe carries the host gang's factor.
    ctx.economy_strength = 100;
    const int v = w->sale_value_at(mine[0]->fine_col, mine[0]->fine_row);
    goc::core::BusinessContext vc = ctx;
    vc.economy_strength = w->economy_strength();
    EXPECT_EQ(v, std::max(0, w->economy()->value(vc, mine[0]->biz_profit)));
    // Releasing the cells drops them from the next census.
    for (auto* c : mine) c->runner_gang = -1;
    w->debug_run_ownership_census();
    EXPECT_EQ(static_cast<int>(rec.owned_per_gang[2]), count_hosted(2, kind));
}
// ---- (the timing half): the ledger block closes after the rollover --
// 0x6D6860 / 0x6D6070 zero the +0x4F0..+0x510 block from the post-rollover
// driver 0x7669D0, AFTER works / warehouse / depot: a works installment the
// rollover posts after the finance core belongs to the closed week (its
// report shows it) and is zeroed unlevied - the live block starts the new
// week empty. Was: the finance core reset the block, so those postings
// rolled into the NEXT week's levy base.
GOC_TEST(ownership_econ7_ledger_closes_after_the_rollover) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = scene1_world();
    EXPECT(w.has_value());
    if (!w) return;
    w->set_ticks_per_week(200);
    w->scheduler().set_speed_level(0);
    auto& cells =
        const_cast<goc::core::CityGrid*>(w->grid())->cells_mutable();
    goc::core::Cell* biz = nullptr;
    for (auto& c : cells)
        if (c.is_business() && c.master_col == 0xFFFF &&
            c.master_row == 0xFFFF && c.runner_gang < 0 &&
            c.runner_entity == 0 && c.works_weeks == 0 && !c.premises) {
            biz = &c;
            break;
        }
    EXPECT(biz != nullptr);
    if (!biz) return;
    biz->runner_gang = 0;
    biz->works_state = 1;          // a repair: the +0x504 lane
    biz->works_weeks = 3;
    biz->works_funded = true;
    biz->works_pool = 3000;        // $1,000 a week
    w->debug_set_gang_cash(0, 1000000);
    const std::uint32_t wk0 = w->week();
    int guard = 0;
    while (w->week() == wk0 && ++guard < 100000) w->advance(0.002);
    EXPECT(w->week() == wk0 + 1);
    const auto& rep = w->last_week().gang_ledgers;
    EXPECT(!rep.empty());
    if (rep.empty()) return;
    std::printf("  closed week protection lane $%lld; live block $%lld\n",
                static_cast<long long>(rep[0].protection_paid),
                static_cast<long long>(w->gangs()[0].ledger.protection_paid));
    EXPECT(rep[0].protection_paid >= 1000);              // on the closed week
    EXPECT_EQ(w->gangs()[0].ledger.protection_paid, 0ll);   // zeroed unlevied
}