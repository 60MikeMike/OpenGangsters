// Armed-order target modes + the retail rotate glide math.
//
// §2 — the street-view mode machine (view +0x1E0, StreetView_UpdateStripAndKeys
// 0x709380): raw keys F1-F4 (DIK 0x3B-0x3E) arm modes 0-3, End (0xCF) mode 4;
// the click handler (0x708470) consumes armed clicks through
// ArmedOrder_IssueOnTarget 0x70C6D0 with the recovered mode→order-kind table
// (kill 26 / assault 24 / tail 29 / move-to-cell 0 / stop; net 11/12/13/10/18),
// and StreetView_CursorForHit 0x707860 shows Sprites.spr frame 21+mode over the
// client while a mode 0-3 is armed (mode 4 never overrides — it issues
// immediately per-frame and auto-disarms).
//
// §7 — the rotate glide (StreetView_GlideStep 0x707EB0): arm (+0x148, cursor
// fr 19) → pivot click → block centre 96*(c − c%5) + 240 per axis → per-frame
// exponential ease-out, step = (|remaining| >> 2) + 1 px (x floored at 4 px and
// quantised &~3), input-modal; at arrival the flip flag (+0x13C) toggles about
// the still-centred pivot block.
//
// Pure tables/math only — app.cpp hosts the state machine; tests pin these.
#pragma once

#include "core/orders/orders.h"

namespace goc::game {

// One armed mode row (verbatim). `kind` is the recode OrderKind
// the click issues; `net_cmd` pins the retail net command id as evidence that
// the mapping matches the decompiled table (the SP recode posts locally).
struct ArmedOrderMode {
    int mode;                 // street-view +0x1E0 value
    const char* key;          // recode binding (= the retail raw key)
    const char* name;         // banner/log verb
    core::OrderKind kind;     // order kind issued on a valid target
    int retail_kind;          // the retail order-kind byte (OTGT +0xC)
    int net_cmd;              // retail net command id (11/12/13/10/18)
    int cursor_frame;         // Sprites.spr frame while armed (-1 = none)
    bool cell_target;         // mode 3 takes CELL targets; 0-2 persons only
};

// F1 kill / F2 assault / F3 tail / F4 move-to-cell / End stop. Mode 4's
// OrderKind slot is unused (stop = drop-all-orders; retail issues kind 0 with
// flags 2|0x10|0x100 and no target — the recode equivalent is the order-book
// STOP verb, OrderSystem::clear).
inline constexpr ArmedOrderMode kArmedOrderModes[5] = {
    {0, "F1", "KILL", core::OrderKind::KillPerson, 0x1A, 11, 21, false},
    {1, "F2", "ASSAULT", core::OrderKind::AssaultPerson, 0x18, 12, 22, false},
    {2, "F3", "TAIL", core::OrderKind::TailPerson, 0x1D, 13, 23, false},
    {3, "F4", "MOVE TO", core::OrderKind::GoTo, 0x00, 10, 24, true},
    {4, "End", "STOP", core::OrderKind::GoTo, 0x00, 18, -1, false},
};

// Sprites.spr frame for the rotate pivot-pick arm (0x148
// armed → client crosshair 10 becomes fr 19).
inline constexpr int kRotatePivotCursorFrame = 19;

// ---- §7 glide math (0x707EB0, exact) ---------------------------------------
// Per-axis step toward the target. X: step = ((|rem| >> 2) + 1) & ~3, floored
// at 4 px (the blitter's 4-px x alignment; the pivot target x is quantised
// &~3 so aligned positions stay aligned). Y: step = (|rem| >> 2) + 1 (min 1).
// Both clamp to |rem| so the final step lands exactly (with retail's aligned
// x this clamp only fires on the landing step, identical to the original).

inline int glide_step_x(int remaining_abs) {
    int step = ((remaining_abs >> 2) + 1) & ~3;
    if (step < 4) step = 4;
    return step > remaining_abs ? remaining_abs : step;
}

inline int glide_step_y(int remaining_abs) {
    const int step = (remaining_abs >> 2) + 1;
    return step > remaining_abs ? remaining_abs : step;
}

// The pivot block centre (step 2): retail maps the clicked cell to
// its 5×5 block and targets the block CENTRE, 96*(c − c%5) + 240 map px per
// axis = the centre of cell (c − c%5 + 2). Returned in fine-cell coords; the
// caller projects it through IsoView::cell_centre_view.
inline void rotate_pivot_cell(int fc, int fr, int& bc, int& br) {
    bc = fc - fc % 5 + 2;
    br = fr - fr % 5 + 2;
}

}  // namespace goc::game
