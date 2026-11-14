#include "game/ui/legend_windows.h"

#include <algorithm>
#include <cctype>
#include <numeric>

#include "core/sim/world.h"
#include "game/spr_font.h"
#include "game/pixel_font.h"
#include "game/ui/chrome.h"
#include "game/ui/scaled_blit.h"
#include "game/world_queries.h"

namespace goc::game::ui {

namespace {
constexpr int kLegendX = 400, kLegendY = 70;   // 0x754960: all three
constexpr int kStyle8H = 23;                    // the strip band (0x407A72)
constexpr int kStyle8Fr = 72;                   // All / Owned / Protected

bool name_less(const std::string& a, const std::string& b) {
    const std::size_t n = std::min(a.size(), b.size());
    for (std::size_t i = 0; i < n; ++i) {
        const int ca = std::tolower(static_cast<unsigned char>(a[i]));
        const int cb = std::tolower(static_cast<unsigned char>(b[i]));
        if (ca != cb) return ca < cb;
    }
    return a.size() < b.size();
}
}  // namespace

void ScrollList::place(int screen_h) {
    const int n = static_cast<int>(rows.size());
    visible = n;
    scrolls = false;
    if (row_h > 0 && y + n * row_h > screen_h) {
        visible = std::max(1, (screen_h - y) / row_h);
        scrolls = visible < n;
    }
    first = std::clamp(first, 0, std::max(0, n - visible));
}

void ScrollList::thumb(int& track_h, int& thumb_y, int& thumb_h) const {
    const int n = std::max(1, static_cast<int>(rows.size()));
    track_h = std::max(0, total_h() - 2 * arrow_h);
    thumb_h = track_h * visible / n;
    thumb_y = track_h * first / n;
    if (first + visible >= n) thumb_y = track_h - thumb_h;
}

bool ScrollList::press(int px, int py) {
    const int h = total_h();
    if (px < x || py < y || py >= y + h || px >= x + w) return false;
    if (scrolls && px >= x + w - arrow_w) {
        const int n = static_cast<int>(rows.size());
        if (py < y + arrow_h) first = std::max(0, first - 1);
        else if (py >= y + h - arrow_h)
            first = std::min(std::max(0, n - visible), first + 1);
        return true;
    }
    const int r = first + (py - y) / std::max(1, row_h);
    if (r < static_cast<int>(rows.size())) sel = r;
    return true;
}

void LegendWindows::build_kind_list(const data::EconomicsTable& t,
                                    std::vector<std::string>& names,
                                    std::vector<int>& kinds) {
    const core::BusinessRows br = core::BusinessRows::of(t);
    std::vector<int> all;
    for (int i = 0; i < br.legal + 15; ++i)
        if (!br.name_of(t, i).empty()) all.push_back(i);
    std::stable_sort(all.begin(), all.end(), [&](int a, int b) {
        return name_less(br.name_of(t, a), br.name_of(t, b));
    });
    names.clear();
    kinds = all;
    for (int k : all) names.push_back(br.name_of(t, k));
}

void LegendWindows::open_kind_list(ScrollList& l, int y, int screen_h) {
    const SprFont* f = assets_.ui_font ? &*assets_.ui_font : nullptr;
    l = ScrollList{};
    std::vector<int> kinds;
    if (assets_.econ) build_kind_list(*assets_.econ, l.rows, kinds);
    kinds_ = std::move(kinds);
    l.x = kLegendX;
    l.y = y;
    l.row_h = f ? f->line_height() : 9;
    int wide = 0;
    for (const std::string& r : l.rows)
        wide = std::max(wide, f ? f->text_width(r, 1.0f) : 6 * static_cast<int>(r.size()));
    if (assets_.arrows_bank && assets_.arrows_bank->size() >= 2) {
        l.arrow_w = (*assets_.arrows_bank)[0].w;
        l.arrow_h = (*assets_.arrows_bank)[1].h;
    }
    l.place(screen_h);
    l.w = wide + 4 + (l.scrolls ? l.arrow_w : 0);   // 0x6FEBD0: widest + 4
}

void LegendWindows::sync(unsigned layers, const core::World& world,
                         const WorldQueries& wq, int local_gang, int screen_h,
                         int S) {
    const int sh = screen_h / std::max(1, S);
    const bool want_lt = (layers & 8u) != 0;
    if (want_lt && !lt_open_) {
        // 0x7006F0: gang+0xFC's lieutenants; "None" when empty.
        lts_ = ScrollList{};
        lt_index1_.clear();
        const auto& all = world.entities().all();
        for (std::size_t i = 0; i < all.size(); ++i)
            if (all[i].kind == core::EntityKind::Person && all[i].alive &&
                all[i].raw_tag == 28 && all[i].gang == local_gang) {
                lts_.rows.push_back(wq.person_nick_sur(i));
                lt_index1_.push_back(static_cast<std::uint32_t>(i) + 1);
            }
        if (lts_.rows.empty()) lts_.rows.push_back("None");
        const SprFont* f = assets_.ui_font ? &*assets_.ui_font : nullptr;
        lts_.x = kLegendX;
        lts_.y = kLegendY;
        lts_.row_h = f ? f->line_height() : 9;
        lts_.sel = 0;
        int wide = 70;   // 0x7006F0: max(listW, 70) + 8
        for (const std::string& r : lts_.rows)
            wide = std::max(wide, f ? f->text_width(r, 1.0f) : 0);
        lts_.place(sh);
        lts_.w = wide + 8;
        lt_open_ = true;
    } else if (!want_lt) {
        lt_open_ = false;
    }
    const bool want_control = (layers & 0x20u) != 0;
    if (want_control && !control_open_) {
        open_kind_list(control_, kLegendY + kStyle8H, sh);
        control_mode_ = 0;
        control_open_ = true;
    } else if (!want_control) {
        control_open_ = false;
    }
    const bool want_types = (layers & 0x100u) != 0;
    if (want_types && !types_open_) {
        open_kind_list(types_, kLegendY, sh);
        types_open_ = true;
    } else if (!want_types) {
        types_open_ = false;
    }
}

void LegendWindows::close_all() {
    lt_open_ = control_open_ = types_open_ = false;
}

bool LegendWindows::click(float x, float y, int S) {
    const int s = std::max(1, S);
    const int px = static_cast<int>(x) / s, py = static_cast<int>(y) / s;
    if (control_open_) {
        const auto& ic = assets_.winicons_bank;
        int fx = kLegendX;
        for (int i = 0; i < 3 && ic; ++i) {
            const std::size_t fr = static_cast<std::size_t>(kStyle8Fr + i);
            if (fr >= ic->size()) break;
            const int w = (*ic)[fr].w;
            if (py >= kLegendY && py < kLegendY + kStyle8H && px >= fx && px < fx + w) {
                control_mode_ = i;
                return true;
            }
            fx += w;
        }
        if (control_.press(px, py)) return true;
    }
    if (types_open_ && types_.press(px, py)) return true;
    if (lt_open_ && lts_.press(px, py)) return true;
    return false;
}

int LegendWindows::kind_pick() const {
    const ScrollList* l = control_open_ ? &control_ : types_open_ ? &types_ : nullptr;
    if (!l || l->sel < 0 || l->sel >= static_cast<int>(kinds_.size())) return -1;
    return kinds_[static_cast<std::size_t>(l->sel)];
}

std::uint32_t LegendWindows::lieutenant() const {
    if (!lt_open_ || lts_.sel < 0 ||
        lts_.sel >= static_cast<int>(lt_index1_.size()))
        return 0;
    return lt_index1_[static_cast<std::size_t>(lts_.sel)];
}

void LegendWindows::draw_list(present::Framebuffer& fb, const ScrollList& l,
                              int S) const {
    const SprFont* f = assets_.ui_font ? &*assets_.ui_font : nullptr;
    const int s = std::max(1, S);
    const int h = l.total_h();
    const auto pal = [&](int i) {
        return assets_.pal ? (*assets_.pal)[static_cast<std::uint8_t>(i)]
                           : assets::Rgba{0, 0, 0, 255};
    };
    fill_rect(fb, l.x * s, l.y * s, l.w * s, h * s, pal(240));   // 0x543440
    const int text_w = l.scrolls ? l.w - l.arrow_w : l.w;
    for (int i = 0; i < l.visible; ++i) {
        const int r = l.first + i;
        if (r >= static_cast<int>(l.rows.size())) break;
        const int ry = l.y + i * l.row_h;
        if (r == l.sel)
            fill_rect(fb, l.x * s, ry * s, text_w * s, l.row_h * s, pal(251));
        if (f)
            f->draw(fb, (l.x + 2) * s, ry * s, l.rows[static_cast<std::size_t>(r)],
                    assets::Rgba{20, 14, 8, 255}, static_cast<float>(s));
    }
    if (!l.scrolls) return;
    const int bx = l.x + l.w - l.arrow_w;
    int track = 0, ty = 0, th = 0;
    l.thumb(track, ty, th);
    fill_rect(fb, bx * s, (l.y + l.arrow_h) * s, l.arrow_w * s, track * s, pal(168));
    fill_rect(fb, (bx + 1) * s, (l.y + l.arrow_h + ty) * s, (l.arrow_w - 2) * s,
              th * s, pal(102));
    if (assets_.arrows_bank && assets_.arrows_bank->size() >= 2) {
        const auto& up = (*assets_.arrows_bank)[0];
        const auto& dn = (*assets_.arrows_bank)[1];
        draw_sprite_scaled(fb, up, bx * s, l.y * s, up.w * s, up.h * s);
        draw_sprite_scaled(fb, dn, bx * s, (l.y + h - l.arrow_h) * s, dn.w * s, dn.h * s);
    }
}

void LegendWindows::draw(present::Framebuffer& fb, int S) const {
    const int s = std::max(1, S);
    if (lt_open_) draw_list(fb, lts_, S);
    if (types_open_) draw_list(fb, types_, S);
    if (control_open_) {
        draw_list(fb, control_, S);
        const auto& ic = assets_.winicons_bank;
        int fx = kLegendX;
        for (int i = 0; i < 3 && ic; ++i) {
            const std::size_t fr = static_cast<std::size_t>(kStyle8Fr + i);
            if (fr >= ic->size()) break;
            const auto& a = (*ic)[fr];
            draw_sprite_scaled(fb, a, fx * s, kLegendY * s, a.w * s, a.h * s);
            // 0x543440: the selected slot's face 100 / 101 / 102 (value - 1).
            const std::size_t lit = static_cast<std::size_t>(99 + i);
            if (i == control_mode_ && lit < ic->size()) {
                const auto& b = (*ic)[lit];
                draw_sprite_scaled(fb, b, fx * s, kLegendY * s, b.w * s, b.h * s);
            }
            fx += a.w;
        }
    }
}

}  // namespace goc::game::ui
