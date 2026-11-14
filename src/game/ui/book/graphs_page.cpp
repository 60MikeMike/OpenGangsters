#include "game/ui/book/graphs_page.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#include "core/sim/world.h"
#include "game/cell_info.h"
#include "game/pixel_font.h"
#include "game/ui/graphs_layout.h"
#include "game/ui/hud_style.h"
#include "game/world_queries.h"

namespace goc::game::ui::book {

using assets::Rgba;

void GraphsPage::layout(const PageSpace& ps, WidgetList& wl) const {
    for (int t = 0; t < 11; ++t)
        wl.add(kGraphIconId0 + t,
               page_widget(ps, graph_icon_x(t), kGraphIconY - 2, kGraphIconW,
                           kGraphIconH),
               [this, t] {
                   BookState& st = bx_.st;
                   if (t < 7)
                       st.graph_series = t;
                   else if (t < 9)
                       st.graph_bars = t == 8;
                   else
                       st.graph_all = t == 10;
                   bx_.cues.play(UiCue::Click);
               });
}

// The body below is the spread's draw verbatim (the hover probe excepted:
// the icon under the pointer comes from the page's widget list); the
// preamble binds its names to this page's context.
void GraphsPage::draw(const BookPaint& p, float mx, float my) const {
    const core::World& world = bx_.app.world;
    BookState& clip = bx_.st;
    const auto& ui_font = bx_.app.assets.ui_font;
    present::Framebuffer& out = p.out;
    const PageSpace& ps = p.ps;
    const auto& mg_gs = bx_.app.assets.mg_gs;
    const auto& mg_gs1 = bx_.app.assets.mg_gs1;
    const auto put_hot = [&](const std::optional<assets::SpriteBank>& b0,
                             std::size_t fr, int x, int y) {
        p.put_hot(b0, fr, x, y);
    };
    const auto put_at = [&](const std::optional<assets::SpriteBank>& b0,
                            std::size_t fr, int wx, int wy, bool hot) {
        p.put_at(b0, fr, wx, wy, hot);
    };
    // Graphs (mode 12) — W-C: the AUTHORED full-spread page
    // (row 3; retail setMode(12,12)). GraphScreen1 fr0
    // = the framed parchment plot canvas + scroll header + four
    // gang legend plaques at (47,39); the ELEVEN authored icon
    // triples at (129+35i,385) pick the seven series (Overall Power, Assets,
    // Territory, Manpower, Gang Loyalty,
    // Crimes, Suspicion — tooltip rows 442..447) and Line / Bar
    // / Your Data / All Data (448..451); the plot draws INTO the
    // parchment with scale-aware strokes (never per-640-px
    // dots). Data: the last-8-weeks window (the retail 8x24-
    // dword ring).
    // 0x477E70, surface 0x43E730, legend 0x440390. The header is the
    // series' own caption at rec +38 (110,56 / 146,67), colour 21, left aligned; the
    // old capitals and "Week n" are not in the exe.
    static const char* kSeries[7] = {
        "Overall Power Rating", "Assets",       "Territory Controlled", "Manpower",
        "Gang Loyalty",         "Crimes",       "Suspicion"};
    static const char* kYTitle[7] = {"Power (%)", "Assets ($)", "Territory (Blocks)",
                                     "Manpower", "Loyalty (%)", "Crimes", "Suspicion"};
    const int si = std::clamp(clip.graph_series, 0, 6);
    p.put_hotB(mg_gs1, 0, ui::kBGraphPlate);
    p.textB(ui::B{110, 56, 146, 67}, kSeries[si], (*bx_.app.assets.pal)[21]);
    // The 11-icon control row: lit face on the active series /
    // view modes; hover names the icon (the authored tooltip
    // captions).
    {
        // The hovered icon = the widget under the draw-time
        // pointer in this pass's list (the click / cursor rects).
        WidgetList wl;
        layout(ps, wl);
        wl.hover(mx, my);
        for (int t = 0; t < 11; ++t) {
            const int ix = ui::graph_icon_x(t);
            const bool lit =
                t < 7 ? (si == t)
                      : (t == 7    ? !clip.graph_bars
                         : t == 8  ? clip.graph_bars
                         : t == 9  ? !clip.graph_all
                                   : clip.graph_all);
            // W-D: authored 800 icon row (159+44i / view 472+44i
            // at y 481).
            if (ps.hi) {
                const int wx =
                    ps.ox +
                    static_cast<int>(
                        (t < 7 ? ui::kBGraphIcon0.x8 +
                                     ui::kGraphIconPitch8 * t
                               : ui::kBGraphView0.x8 +
                                     ui::kGraphIconPitch8 *
                                         (t - 7)) *
                        ps.s);
                const int wy =
                    ps.oy +
                    static_cast<int>(ui::kBGraphIcon0.y8 * ps.s);
                put_at(mg_gs,
                       ui::graph_icon_fr(t) + (lit ? 1u : 0u), wx,
                       wy, true);
            } else {
                put_hot(mg_gs,
                        ui::graph_icon_fr(t) + (lit ? 1u : 0u), ix,
                        ui::kGraphIconY);
            }
        }
    }
    // The sampled window: history entries carrying series data.
    const auto& hist = world.history();
    std::vector<const core::WeekStat*> win;
    for (const auto& s : hist)
        if (!s.gang_power.empty()) win.push_back(&s);
    if (win.size() > 8)
        win.erase(win.begin(),
                  win.begin() + static_cast<std::ptrdiff_t>(
                                    win.size() - 8));
    const std::size_t human = human_gang_slot(world);
    const auto sample = [&](const core::WeekStat& s,
                            std::size_t g) -> long long {
        if (g >= s.gang_power.size()) return 0;
        switch (si) {
            case 0: return s.gang_power[g];
            case 1: return s.gang_assets[g];
            case 2: return s.gang_territory[g];
            case 3: return s.gang_manpower[g];
            case 4: return s.gang_loyalty[g];
            case 5: return s.gang_crimes[g];
            default: return s.gang_suspicion[g];
        }
    };
    // B23: the surface +58 0x7A9DE2 (80,86) 480x266 / (100,107) 600x329, with axes.
    // Reduction: retail's rotated y-title is drawn level at the axis head, and the
    // 21 y steps are 5 labelled ones (their berths were not traced).
    const AppAssets& ga = bx_.app.assets;
    const Rgba c21 = (*ga.pal)[21];
    const int sx = ps.BX(ui::B{80, 86, 100, 107}), sy = ps.BY(ui::B{80, 86, 100, 107});
    const float sf = ps.hi ? ps.s : static_cast<float>(ps.W(1000)) / 1000.0f;
    const int sw = static_cast<int>((ps.hi ? 600.0f : 480.0f) * sf);
    const int sh = static_cast<int>((ps.hi ? 329.0f : 266.0f) * sf);
    const int ml = static_cast<int>((ps.hi ? 58.0f : 46.0f) * sf),
              mb = static_cast<int>((ps.hi ? 36.0f : 28.0f) * sf),
              mt = static_cast<int>((ps.hi ? 22.0f : 18.0f) * sf),
              mr = static_cast<int>(8.0f * sf);
    const int gx = sx + ml, gy = sy + mt, gw = sw - ml - mr, gh = sh - mt - mb;
    const int lw = std::max(1, static_cast<int>(ps.ts + 0.5f));
    fill_rect_alpha(out, gx, gy, lw, gh + lw, c21, 255);
    fill_rect_alpha(out, gx, gy + gh, gw, lw, c21, 255);
    // 0x43E730's labels: %i, %iK, x.yM.
    const auto axis_label = [](long long v) {
        char t[32];
        const long long a2 = v < 0 ? -v : v;
        if (a2 >= 1000000)
            std::snprintf(t, sizeof(t), "%lld.%lldM", v / 1000000, (a2 % 1000000) / 100000);
        else if (a2 >= 1000)
            std::snprintf(t, sizeof(t), "%lldK", v / 1000);
        else
            std::snprintf(t, sizeof(t), "%lld", v);
        return std::string(t);
    };
    long long lo = 0, hi = 1;
    for (const auto* s : win)
        for (std::size_t g = 0; g < world.gangs().size(); ++g) {
            if (!world.gangs()[g].active) continue;
            if (!clip.graph_all && g != human) continue;
            lo = std::min(lo, sample(*s, g));
            hi = std::max(hi, sample(*s, g));
        }
    if (ui_font) {
        ui_font->draw(out, sx, sy, kYTitle[si], c21, ps.ts);
        for (int t = 0; t <= 4; ++t) {
            const long long v = lo + (hi - lo) * t / 4;
            const int ty = gy + gh - gh * t / 4;
            fill_rect_alpha(out, gx - 4 * lw, ty, 4 * lw, lw, c21, 255);
            ui_font->draw(out, sx, ty - ps.W(6), axis_label(v), c21, ps.ts);
        }
        ui_font->draw_centred(out, gx + gw / 2, gy + gh + ps.W(12), "Week", c21, ps.ts);
    }
    static constexpr int kGangInk[4] = {188, 8, 227, 209};   // LUT 0x7AF9FC
    const int nw = static_cast<int>(win.size());
    const double span = static_cast<double>(hi - lo);
    const int slot = gw / 8;
    if (ui_font)
        for (int i = 0; i < nw; ++i)
            ui_font->draw_centred(out, gx + slot * i + slot / 2, gy + gh + lw,
                                  std::to_string(win[static_cast<std::size_t>(i)]->week),
                                  c21, ps.ts);
    for (std::size_t g = 0; g < world.gangs().size(); ++g) {
        if (!world.gangs()[g].active) continue;
        if (!clip.graph_all && g != human) continue;
        const Rgba col = (*ga.pal)[static_cast<std::uint8_t>(kGangInk[world.gangs()[g].colour_index & 3])];
        int px = -1, py = -1;
        for (int i = 0; i < nw; ++i) {
            const double v = (static_cast<double>(sample(*win[static_cast<std::size_t>(i)], g)) -
                              static_cast<double>(lo)) / (span > 0 ? span : 1);
            if (clip.graph_bars) {
                // Slot = plot / 8, one (slot >> 2) - 1 column per gang from the axis.
                const int cw = std::max(1, (slot >> 2) - 1);
                const int bx = gx + i * slot + static_cast<int>(g) * (cw + 1);
                const int bh2 = static_cast<int>(v * gh);
                fill_rect_alpha(out, bx, gy + gh - bh2, cw, std::max(1, bh2), col, 255);
                continue;
            }
            const int cx = gx + slot * i + slot / 2;
            const int cy = gy + gh - static_cast<int>(v * gh);
            if (px >= 0) {
                const int steps = std::max(std::abs(cx - px), std::abs(cy - py));
                for (int s2 = 0; s2 <= steps; ++s2)
                    fill_rect_alpha(out, px + (cx - px) * s2 / std::max(1, steps) - lw / 2,
                                    py + (cy - py) * s2 / std::max(1, steps) - lw / 2, lw, lw, col, 255);
            }
            fill_rect_alpha(out, cx - lw, cy - lw, 2 * lw, 2 * lw, col, 255);
            px = cx;
            py = cy;
        }
    }
    // Legend (0x440390): the gang's name on its colour's plaque, every live gang.
    static constexpr ui::B kLegend[4] = {{60, 434, 74, 543}, {194, 434, 241, 543},
                                         {328, 434, 408, 543}, {461, 434, 575, 543}};
    for (std::size_t g = 0; g < world.gangs().size(); ++g)
        if (world.gangs()[g].active)
            p.textB(kLegend[world.gangs()[g].colour_index & 3], world.gangs()[g].name, c21);
}

}  // namespace goc::game::ui::book
