// The management book's paint surface — the draw pass's
// blitters over ONE PageSpace (W-D presentation ladder), moved out of
// app.cpp's draw_clipboard so the page modules (game/ui/book/*) and the
// spread chrome paint through the same arithmetic. put / put_hot paint a
// 640-space berth through the default design map; putB / put_hotB take an
// authored dual berth (ui::B); text tracks the page scale FRACTIONALLY
// (like the menu pages: the integer glyph scale overflowed the 640-space
// records at e.g. 1280x720). Byte-identical to the replaced lambdas.
#pragma once

#include <cstddef>
#include <optional>
#include <string>

#include "assets/spr/spr.h"
#include "game/app_assets.h"
#include "game/ui/book_layout.h"
#include "game/ui/page_space.h"
#include "present/views/iso_view.h"

namespace goc::game::ui::book {

// W-D: the hi-rung bank resolver — swaps a 640 book bank for its 800 twin
// while the hi rung is active. Address-keyed (the call sites keep naming
// the 640 banks); a missing twin falls back.
const std::optional<assets::SpriteBank>& book_bank(
    const AppAssets& a, bool hi, const std::optional<assets::SpriteBank>& lo);

// The book's three ink colours = game.pal indices (spec §2.2 notes):
// 21 body ink, 87 blue, 176 red.
struct BookInks {
    assets::Rgba ink, blue, red;
};
BookInks book_inks(const AppAssets& a);

// Digit renderer (MoneyClip semantics §6): no leading zeros, 0 renders one
// glyph, advance = w+2, centered in the record box; base+10 = '$' prefix.
// S is the page scale (fractional, like the art blits).
void draw_digits(present::Framebuffer& out, const assets::SpriteBank& bank,
                 std::size_t base, int bx, int by, int bw, int bh,
                 long long value, bool dollar, float S);

class BookPaint {
public:
    BookPaint(present::Framebuffer& out, const PageSpace& ps,
              const AppAssets& assets)
        : out(out), ps(ps), assets(assets) {}

    present::Framebuffer& out;
    const PageSpace& ps;
    const AppAssets& assets;

    // Bank resolve (640 name -> the active rung's art).
    const std::optional<assets::SpriteBank>& bk(
        const std::optional<assets::SpriteBank>& b) const {
        return book_bank(assets, ps.hi, b);
    }
    // Frame pixel sizes are set-native: mapped through W() on the 640
    // rung, raw*s on the hi rung (the 800 art is already 1.25x the design
    // size); `hot` applies the frame's authored hotspot.
    void put_at(const std::optional<assets::SpriteBank>& b0, std::size_t fr,
                int wx, int wy, bool hot) const;
    void put(const std::optional<assets::SpriteBank>& b0, std::size_t fr,
             int x, int y) const {
        put_at(b0, fr, ps.X(x), ps.Y(y), false);
    }
    void put_hot(const std::optional<assets::SpriteBank>& b0,
                 std::size_t fr, int x, int y) const {
        put_at(b0, fr, ps.X(x), ps.Y(y), true);
    }
    void putB(const std::optional<assets::SpriteBank>& b0, std::size_t fr,
              const B& b) const {
        put_at(b0, fr, ps.BX(b), ps.BY(b), false);
    }
    void put_hotB(const std::optional<assets::SpriteBank>& b0,
                  std::size_t fr, const B& b) const {
        put_at(b0, fr, ps.BX(b), ps.BY(b), true);
    }
    // The panel font at a 640-space berth / an authored dual berth.
    int text_dy() const;   // the rung's text-widget y bias (0x6298E0)
    void text(int x, int y, const std::string& t, assets::Rgba ink) const;
    void textB(const B& b, const std::string& t, assets::Rgba ink) const;
};

}  // namespace goc::game::ui::book
