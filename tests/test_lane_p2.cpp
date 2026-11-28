// (red after V5 d): the ambient cars cross the avenue bands.
//
// The car router's ray flood 0x5F6880 admits 54 and the medians 37 / 38
// (005F6880.txt:277-283), so an east-west street runs straight over a
// north-south band on its lane rows (y%5 == 4 westbound, y%5 == 0 eastbound,
// the merge rules :289-375). The recode's lane net had the median fenced out
// and 54 one-way along its band only: every street ended at a band, trips
// could not reach their doors and the cars circled on the bands. Retail's
// moving cars (vehicles_retail_scene1.txt, Scene1 week 1,
// a pair of reads 8 ticks apart every 200): tag 12 carriageway 74.08%,
// boulevard 23.92%, median 2.00%; tag 13 75.33% / 23.11% / 1.56%. The
// recode before: tag 12 boulevard 75.79%, median 0.00%; tag 13 66.06% /
// 0.34%. The classes are the: carriageway shapes 0..7 and 16..19,
// boulevard 8..15 and 54 / 55, median 37..39.
#include <array>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::data::Bytes;

namespace {

std::optional<goc::core::World> scene1_world() {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat", std::ios::binary);
    if (!f) return std::nullopt;
    Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    goc::core::World w;
    if (!w.load(secs)) return std::nullopt;
    return w;
}

}  // namespace

GOC_TEST(p2_cars_cross_the_avenue_bands_0x5F6880) {
    auto w = scene1_world();
    if (!w) return;
    constexpr int kPeriod = 200, kGap = 8, kTicks = 4800;   // one retail day
    struct V {
        std::size_t idx;
        int tag, x, y, sx, sy;
    };
    const auto snap = [&] {
        std::vector<V> out;
        const auto& all = w->entities().all();
        for (std::size_t i = 0; i < all.size(); ++i) {
            const auto& e = all[i];
            if (e.kind != goc::core::EntityKind::Vehicle || !e.on_map()) continue;
            if (e.raw_tag != 12 && e.raw_tag != 13) continue;
            out.push_back({i, e.raw_tag, e.fine_col, e.fine_row, e.sub_x, e.sub_y});
        }
        return out;
    };
    // [tag 12, tag 13] x [carriageway, boulevard, median]
    std::array<std::array<long, 3>, 2> n{};
    for (int t = 0; t < kTicks; t += kPeriod) {
        w->debug_run_ticks(kPeriod - kGap);
        const auto a = snap();
        w->debug_run_ticks(kGap);
        const auto b = snap();
        for (std::size_t k = 0; k < a.size() && k < b.size(); ++k) {
            const V& p = a[k];
            const V& q = b[k];
            if (p.idx != q.idx) continue;
            if (p.x == q.x && p.y == q.y && p.sx == q.sx && p.sy == q.sy) continue;
            const auto* c = w->grid()->at(static_cast<std::uint32_t>(q.x),
                                          static_cast<std::uint32_t>(q.y));
            if (!c || c->type != 0) continue;
            const int s = c->shape;
            const int cls = (s <= 7 || (s >= 16 && s <= 19))              ? 0
                            : ((s >= 8 && s <= 15) || s == 54 || s == 55) ? 1
                            : (s >= 37 && s <= 39)                        ? 2
                                                                          : -1;
            if (cls >= 0) ++n[q.tag == 13 ? 1 : 0][static_cast<std::size_t>(cls)];
        }
    }
    for (std::size_t g = 0; g < 2; ++g) {
        const long tot = n[g][0] + n[g][1] + n[g][2];
        EXPECT(tot > 1000);
        if (tot <= 0) continue;
        const double boul = 100.0 * static_cast<double>(n[g][1]) / static_cast<double>(tot);
        const double med = 100.0 * static_cast<double>(n[g][2]) / static_cast<double>(tot);
        std::printf("  tag %d moving %ld: carriageway %.2f%% boulevard %.2f%% median %.2f%%\n",
                    g ? 13 : 12, tot,
                    100.0 * static_cast<double>(n[g][0]) / static_cast<double>(tot), boul, med);
        // Retail 23.92% / 23.11% on the bands and 2.00% / 1.56% across the medians.
        EXPECT(boul >= 15.0 && boul <= 32.0);
        EXPECT(med >= 0.75);
    }
}
