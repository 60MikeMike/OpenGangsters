// Retail orders-book VERB-PICKER tables — wave-7 finisher plus
// this lane's +5344 resolution (static corpus, wave-7 verb-picker lane).
//
// THE SURFACE: the right orders page draws ONE of FOUR authored 16-byte
// strip records (right-page-common table +286+16k, mgmt spec §2.1/§2.2):
// bank 2 = LieutenantsRightScreen.spr, position (324,43)@640, offsTab 3
// (the 34-px 11-slot vertical column, §2.3). Each variant is a base PLATE
// frame with every verb face BAKED IN plus two per-item frame runs:
// state 1 = lit/selected face (frState1+i, red-ring highlight authored),
// state 2 = parchment cover that HIDES the slot (frState2+i — the roster
// strip fr71 cover model, QA7-03), state 0 = nothing drawn (the baked
// face shows). Widget ids 743+i in every variant.
//
// THE +5344 RESOLUTION (the finisher's one open datum, resolved static):
// the variant pick is NOT per unit kind — it is the selected ORDER
// CATEGORY tab. Writer chain: the gang-page click handler 0x5E5E70 maps
// widget ids 729..732 — the LEFT-page 4-tab strip at (243,44), LieutLeft
// fr83 column plate / fr53+i lit / fr57+i cover, offsTab 2, captions
// 152..155 "Business Orders" / "Personnel Orders" / "Minor Crimes" /
// "Violent Crimes" — to `book+5336 = book+5344 = id − 729`; the
// order-detail entry 0x5B5340 re-selects the same category/item pair for
// every existing order (cases 1..0x17); the caption-base writer 0x5B1D70
// computes the retail UI order id as `base[+5336] + item(+5340)` with
// bases {1,8,13,18} — exactly the four strips' 7/5/5/6 item counts.
// Verb identity below = the 0x5B3892 sim-kind→UI-id translation joined
// onto the Tooltips.dat caption run (383+ / 391+ / 181+ / 187+).
#pragma once

#include <cstddef>
#include <cstdint>

namespace goc::game::ui {

struct BookVerb {
    std::uint8_t kind;       // sim OrderKind byte (0x5B3892 join)
    std::uint8_t ui_id;      // retail UI order id (0x5AA9B0 enum)
    std::uint16_t caption;   // Tooltips.dat row (hover caption)
    const char* name;        // fallback label when Tooltips.dat is absent
    bool needs_target;       // arm a map pick before the confirm
    bool person_target;      // pick resolves to the nearest person
};

struct VerbCat {
    const char* name;        // tab caption (Tooltips.dat rows 152..155)
    std::uint16_t caption;   // that row id
    const BookVerb* verbs;
    int count;
    std::size_t base_fr;     // LieutRight strip base plate frame
    std::size_t lit_fr;      // state-1 run (lit/selected faces)
    std::size_t cover_fr;    // state-2 run (parchment slot covers)
};

// k=0 — BUSINESS ORDERS (UI ids 1..7, captions 383..389).
inline constexpr BookVerb kVerbsBusiness[7] = {
    {0x06, 1, 383, "Buy Premises", true, false},
    {0x09, 2, 384, "Set up Business", true, false},
    {0x02, 3, 385, "Run Business", true, false},
    {0x07, 4, 386, "Collect Protection", true, false},
    {0x05, 5, 387, "Adjust Protection", false, false},
    {0x1F, 6, 388, "Export", true, false},
    {0x08, 7, 389, "Donate", true, false},
};
// k=1 — PERSONNEL ORDERS (UI ids 8..12, captions 391..395).
inline constexpr BookVerb kVerbsPersonnel[5] = {
    {0x01, 8, 391, "Guard Business", true, false},
    {0x0E, 9, 392, "Patrol", false, false},
    {0x0C, 10, 393, "Explore", true, false},
    {0x0F, 11, 394, "Recruit", true, false},
    {0x00, 12, 395, "Go to", true, false},
};
// k=2 — MINOR CRIMES (UI ids 13..17, captions 181..185).
inline constexpr BookVerb kVerbsMinor[5] = {
    {0x11, 13, 181, "Bribe", true, true},
    {0x13, 14, 182, "Intimidate", true, true},
    {0x12, 15, 183, "Extort", true, false},
    {0x15, 16, 184, "Raid", true, false},
    {0x14, 17, 185, "Kidnap", true, true},
};
// k=3 — VIOLENT CRIMES (UI ids 18..23, captions 187..192).
inline constexpr BookVerb kVerbsViolent[6] = {
    {0x1B, 18, 187, "Smash Up", true, false},
    {0x18, 19, 188, "Assault", true, true},
    {0x1C, 20, 189, "Torch", true, false},
    {0x19, 21, 190, "Bomb", true, false},
    {0x1A, 22, 191, "Kill", true, true},
    {0x17, 23, 192, "Ambush", true, false},
};

// The four strip-record variants (+286+16k rows, both resolution sets
// agree on banks/frames/counts; 640 positions used).
inline constexpr VerbCat kVerbCats[4] = {
    {"Business Orders", 152, kVerbsBusiness, 7, 28, 93, 100},
    {"Personnel Orders", 153, kVerbsPersonnel, 5, 29, 30, 36},
    {"Minor Crimes", 154, kVerbsMinor, 5, 42, 43, 48},
    {"Violent Crimes", 155, kVerbsViolent, 6, 53, 54, 60},
};

// Geometry (640 set). Strip record position + offsTab-3 item offsets.
inline constexpr int kVerbStripX = 324;
inline constexpr int kVerbStripY = 43;
inline constexpr int kVerbSlotX = 26;              // offsTab-3 x (all slots)
inline constexpr int kVerbSlotY0 = 6;              // offsTab-3 y0
inline constexpr int kVerbSlotPitch = 34;          // 34-px column
inline constexpr int verb_slot_y(int i) { return kVerbSlotY0 + kVerbSlotPitch * i; }

// Left-page category tab strip (the 729-732 record: (243,44), offsTab 2).
inline constexpr int kCatColX = 243;
inline constexpr int kCatColY = 44;
inline constexpr int kCatSlotX = 17;               // offsTab-2 x
inline constexpr int kCatSlotY[4] = {38, 73, 107, 141};
inline constexpr std::size_t kCatBaseFr = 83;      // LieutLeft column plate
inline constexpr std::size_t kCatLitFr = 53;       // +i lit tab face
inline constexpr std::size_t kCatCoverFr = 57;     // +i parchment cover

// Retail widget-id bases (the click model).
inline constexpr int kVerbIdBase = 743;            // verb slots 743..753
inline constexpr int kCatIdBase = 729;             // category tabs 729..732

}  // namespace goc::game::ui
