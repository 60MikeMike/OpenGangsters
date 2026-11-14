#include "game/ui/book/book_paint.h"

#include <cstdio>
#include <vector>

#include "game/ui/scaled_blit.h"

namespace goc::game::ui::book {

const std::optional<assets::SpriteBank>& book_bank(
    const AppAssets& a, bool hi, const std::optional<assets::SpriteBank>& lo) {
    if (!hi) return lo;
    const std::optional<assets::SpriteBank>* tw = nullptr;
    if (&lo == &a.mg_ll) tw = &a.mh_ll;
    else if (&lo == &a.mg_ll1) tw = &a.mh_ll1;
    else if (&lo == &a.mg_lr) tw = &a.mh_lr;
    else if (&lo == &a.mg_lr1) tw = &a.mh_lr1;
    else if (&lo == &a.mg_lwr1) tw = &a.mh_lwr1;
    else if (&lo == &a.mg_cb1) tw = &a.mh_cb1;
    else if (&lo == &a.mg_lwl) tw = &a.mh_lwl;
    else if (&lo == &a.mg_lwl1) tw = &a.mh_lwl1;
    else if (&lo == &a.mg_lwr) tw = &a.mh_lwr;
    else if (&lo == &a.mg_map) tw = &a.mh_map;
    else if (&lo == &a.mg_spres) tw = &a.mh_spres;
    else if (&lo == &a.mg_spres1) tw = &a.mh_spres1;
    else if (&lo == &a.mg_cb) tw = &a.mh_cb;
    else if (&lo == &a.mg_os) tw = &a.mh_os;
    else if (&lo == &a.mg_os1) tw = &a.mh_os1;
    else if (&lo == &a.mg_cc) tw = &a.mh_cc;
    else if (&lo == &a.mg_gs) tw = &a.mh_gs;
    else if (&lo == &a.mg_gs1) tw = &a.mh_gs1;
    else if (&lo == &a.mg_al) tw = &a.mh_al;
    else if (&lo == &a.mg_ar) tw = &a.mh_ar;
    else if (&lo == &a.mg_dp) tw = &a.mh_dp;
    else if (&lo == &a.mg_dp1) tw = &a.mh_dp1;
    else if (&lo == &a.mg_al1) tw = &a.mh_al1;
    else if (&lo == &a.news_bank) tw = &a.mh_news;
    else if (&lo == &a.news1_bank) tw = &a.mh_news1;
    else if (&lo == &a.sav_bank) tw = &a.mh_sav;
    else if (&lo == &a.sav1_bank) tw = &a.mh_sav1;
    return (tw && tw->has_value()) ? *tw : lo;
}

BookInks book_inks(const AppAssets& a) {
    return BookInks{(*a.pal)[21], (*a.pal)[87], (*a.pal)[176]};
}

void draw_digits(present::Framebuffer& out, const assets::SpriteBank& bank,
                 std::size_t base, int bx, int by, int bw, int bh,
                 long long value, bool dollar, float S) {
    if (base + 10 >= bank.size()) return;
    const auto sw = [&](int v) {
        return static_cast<int>(static_cast<float>(v) * S + 0.5f);
    };
    std::vector<std::size_t> frames;
    if (dollar) frames.push_back(base + 10);
    char buf[24];
    std::snprintf(buf, sizeof(buf), "%lld", value < 0 ? -value : value);
    for (const char* c = buf; *c; ++c)
        frames.push_back(base + static_cast<std::size_t>(*c - '0'));
    int total = 0;
    for (std::size_t f : frames) total += sw(bank[f].w) + sw(2);
    total -= sw(2);
    int x = bx + ((bw - total) >> 1);
    for (std::size_t f : frames) {
        const assets::Sprite& s = bank[f];
        draw_sprite_scaled(out, s, x, by + (bh - sw(s.h)) / 2, sw(s.w),
                           sw(s.h));
        x += sw(s.w) + sw(2);
    }
}

void BookPaint::put_at(const std::optional<assets::SpriteBank>& b0,
                       std::size_t fr, int wx, int wy, bool hot) const {
    const auto& bank = bk(b0);
    if (!bank || fr >= bank->size()) return;
    const assets::Sprite& s = (*bank)[fr];
    if (s.w <= 0) return;
    const int sw = ps.hi ? static_cast<int>(s.w * ps.s) : ps.W(s.w);
    const int sh = ps.hi ? static_cast<int>(s.h * ps.s) : ps.W(s.h);
    const int hx = hot ? static_cast<int>(s.hotspot_x * ps.s) : 0;
    const int hy = hot ? static_cast<int>(s.hotspot_y * ps.s) : 0;
    draw_sprite_scaled(out, s, wx + hx, wy + hy, sw, sh);
}

// The retail text widget blit 0x6298E0: `y + rec.y - 3` when the screen
// width is 640, `y + rec.y` otherwise. Measured on sweep17_extort_jobcard: every
// row's ink stood 3 px above the recode's at 640.
int BookPaint::text_dy() const {
    return ps.hi ? 0 : -static_cast<int>(3.0f * ps.s);
}

void BookPaint::text(int x, int y, const std::string& t,
                     assets::Rgba ink) const {
    if (assets.ui_font)
        assets.ui_font->draw(out, ps.X(x), ps.Y(y) + text_dy(), t, ink, ps.ts);
}

void BookPaint::textB(const B& b, const std::string& t,
                      assets::Rgba ink) const {
    if (assets.ui_font)
        assets.ui_font->draw(out, ps.BX(b), ps.BY(b) + text_dy(), t, ink, ps.ts);
}

}  // namespace goc::game::ui::book
