#include "game/ui/book/book_paint.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <sstream>
#include <string>
#include <vector>

#include "game/spr_font.h"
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

namespace goc::game::ui::book {

void draw_tip_surface(present::Framebuffer& out, const SprFont& f,
                      const assets::Palette& pal, int x, int y,
                      const std::string& text, float s) {
    // The paragraphs (U17: '\n' hard breaks) and their words.
    std::vector<std::vector<std::string>> paras;
    std::size_t nwords = 0;
    {
        std::istringstream ps(text);
        for (std::string line; std::getline(ps, line);) {
            std::istringstream is(line);
            std::vector<std::string> words;
            for (std::string w; is >> w;) words.push_back(w);
            nwords += words.size();
            paras.push_back(std::move(words));
        }
    }
    if (nwords == 0) return;
    const auto wrap = [&](int width) {
        std::vector<std::string> lines;
        for (const std::vector<std::string>& words : paras) {
            std::string cur;
            for (const std::string& w : words) {
                const std::string t = cur.empty() ? w : cur + " " + w;
                if (!cur.empty() && f.text_width(t) > width) {
                    lines.push_back(cur);
                    cur = w;
                } else {
                    cur = t;
                }
            }
            lines.push_back(cur);
        }
        return lines;
    };
    int ww = f.text_width(text);
    if (nwords > 1) {
        ww = 54;
        while (wrap(ww).size() > 2 && ww < 640) ww += 10;
    }
    const std::vector<std::string> lines = wrap(ww);
    const int lh = f.line_height();
    const int w = static_cast<int>(static_cast<float>(ww + 4) * s);
    const int h = static_cast<int>(static_cast<float>(lh * static_cast<int>(lines.size()) + 4) * s);
    x = std::clamp(x, 0, std::max(0, out.w - w));
    y = std::clamp(y, 0, std::max(0, out.h - h));
    const auto put = [&](int px, int py, std::uint8_t c) {
        if (px >= 0 && py >= 0 && px < out.w && py < out.h)
            out.px[static_cast<std::size_t>(py) * out.w + px] = pal[c];
    };
    for (int r = 0; r < h; ++r)
        for (int c = 0; c < w; ++c) {
            std::uint8_t ink = 247;
            if (r == 0) ink = 251;
            else if (r == h - 1) ink = 213;
            else if (c == 0) ink = 213;
            else if (c == w - 1) ink = 251;
            put(x + c, y + r, ink);
        }
    const int pad = static_cast<int>(2.0f * s);
    for (std::size_t i = 0; i < lines.size(); ++i)
        f.draw(out, x + pad,
               y + pad + static_cast<int>(static_cast<float>(lh * static_cast<int>(i)) * s),
               lines[i], pal[9], s);
}

}  // namespace goc::game::ui::book
