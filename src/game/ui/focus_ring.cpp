// The focus ring's paint (focus_ring.h).
#include "game/ui/focus_ring.h"

#include "game/pixel_font.h"
#include "present/views/iso_view.h"

namespace goc::game::ui {

void draw_focus_ring(present::Framebuffer& fb, const FocusRing& f,
                     assets::Rgba colour) {
    if (!f.active()) return;
    const WidgetRect& r = f.rect();
    outline_rect(fb, r.x - 2, r.y - 2, r.w + 4, r.h + 4, 2, colour);
}

}  // namespace goc::game::ui
