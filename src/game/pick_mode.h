#pragma once
// The street view's pick mode as ONE variant. Before, the
// armed-order mode (int armed_mode, street-view +0x1E0), the rotate arm
// (bool rotate_armed, +0x148) and the rotate glide (GlideState, +0x144 /
// +0x140 / +0x120..) were three loose locals kept mutually exclusive by
// hand; the variant makes the exclusivity structural:
//   Idle    — the plain city client (crosshair fr 10)
//   Armed   — target mode 0-3 armed (fr 21+mode; mode 4 STOP
//             never persists: End issues and auto-disarms)
//   Rotate  — the pivot pick is armed (fr 19)
//   Glide   — the camera flies to the pivot block; input is modal
//             (dword_7B3B7C), numpad-5 / Esc abort glide AND flip
//             (StreetView_GlideStep 0x707EB0)
// The book's drag payload (game/ui/drag_payload.h) is NOT a member: a
// street arm survives opening the book (Tab), so an armed mode and a book
// drag can coexist — folding the drag in would change behaviour.
#include <variant>

namespace goc::game {

struct PickIdle {};
struct PickArmed {
    int mode = 0;   // 0 kill / 1 assault / 2 tail / 3 move-to-cell
};
struct PickRotate {};
struct PickGlide {
    bool pending_flip = false;  // +0x140: toggle the flip at arrival
    int cx = 0, cy = 0;         // current scroll point (world px)
    int tx = 0, ty = 0;         // target (block centre; x &~3)
    double acc = 0.0;           // 60 Hz step accumulator
};

using PickMode = std::variant<PickIdle, PickArmed, PickRotate, PickGlide>;

// -1 when no target mode is armed (the old armed_mode encoding).
inline int armed_mode_of(const PickMode& p) {
    const PickArmed* a = std::get_if<PickArmed>(&p);
    return a ? a->mode : -1;
}
inline bool rotate_armed(const PickMode& p) {
    return std::holds_alternative<PickRotate>(p);
}
inline bool gliding(const PickMode& p) {
    return std::holds_alternative<PickGlide>(p);
}
// An arm the Esc / right-click disarm drops (Armed or Rotate).
inline bool pick_armed(const PickMode& p) {
    return std::holds_alternative<PickArmed>(p) ||
           std::holds_alternative<PickRotate>(p);
}

}  // namespace goc::game
