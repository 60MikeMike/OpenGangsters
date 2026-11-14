#include "game/ui/window_stack.h"

#include <algorithm>

namespace goc::game::ui {

void WindowStack::layout(const FrameContext& fc) {
    for (Window* w : wins_)
        if (w) w->layout(fc);
}

void WindowStack::raise(WindowId id) {
    if (is_pinned(id)) return;
    // The floating band starts after the tooltips + the two modal windows.
    auto first = std::find_if(z_.begin(), z_.end(), [](WindowId w) {
        return !is_tooltip(w) && w != WindowId::WeekEnd && w != WindowId::Quit;
    });
    auto at = std::find(z_.begin(), z_.end(), id);
    if (at == z_.end() || at < first) return;
    std::rotate(first, at, at + 1);
}

std::optional<WindowId> WindowStack::click(FrameContext& fc, float x,
                                           float y) {
    for (const WindowId id : z_) {
        Window* w = get(id);
        if (w && w->click(fc, x, y)) {
            raise(id);
            return id;
        }
    }
    return std::nullopt;
}

int WindowStack::cursor(const FrameContext& fc, float x, float y) const {
    int want = kClientCursor;
    for (const WindowId id : z_) {
        if (want != kClientCursor) break;
        const Window* w = get(id);
        if (!w) continue;
        const int c = w->hit(fc, x, y);
        if (c >= 0) want = c;
    }
    return want;
}

void WindowStack::draw(FrameContext& fc) {
    for (auto it = z_.rbegin(); it != z_.rend(); ++it)
        if (Window* w = get(*it)) w->draw(fc);
}

}  // namespace goc::game::ui
