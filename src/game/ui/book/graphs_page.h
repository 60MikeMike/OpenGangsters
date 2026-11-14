// The graphs spread (left/right 12 — retail 705 -> setMode(12,12);
// W-C, ui/graphs_layout.h): GraphScreen1 fr0 = the framed parchment plot
// canvas + scroll header + four gang legend plaques at (47,39); the ELEVEN
// authored icon triples at (129+35i,385) pick the seven series (Overall
// Power, Assets, Territory, Manpower, Gang Loyalty, Crimes,
// Suspicion — tooltip rows 442..447) and Line / Bar / Your Data / All Data
// (448..451); the plot draws INTO the parchment with scale-aware strokes.
// Data: the last-8-weeks window (the retail 8x24-dword ring).
#pragma once

#include "game/ui/book/book_page.h"

namespace goc::game::ui::book {

// The retail widget ids of the eleven icon buttons (graphs_layout.h).
inline constexpr int kGraphIconId0 = 100;   // + icon index 0..10

class GraphsPage {
public:
    explicit GraphsPage(const BookContext& bx) : bx_(bx) {}

    // The eleven icon buttons: the base 32x32 frame at its authored
    // hotspot (retail hit1 measures the frame box).
    void layout(const PageSpace& ps, WidgetList& wl) const;
    // (mx,my) = the draw-time pointer (the hovered icon's caption).
    void draw(const BookPaint& p, float mx, float my) const;

private:
    const BookContext& bx_;
};

}  // namespace goc::game::ui::book
