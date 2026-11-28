// U12: retail's Business-strip cover rule for Set Up
// Business (item 1) and Export (item 5), the Set Up card's size cap / illegal
// gate and its per-size site sets.
//
// Retail builds all of it ONCE per planning-HUD build (HUD ctor 0x5FC220 ->
// 0x5FC8F0 -> 0x5A9CE0 on the territory-overlay sub-object HUD+0x2DAC): the
// site masks (0x5AB500, tail 0x5AF5E0-0x5AF8C7, then 0x5AF9B0) and the strip
// state / cap / illegal bytes (0x5AB220). Booking an order does not re-run
// 0x5AB220; a booked Set Up at a block centre only drops that centre's
// illegal-site bit (0x5B9C00 case 2, @0x5BA250 `add ecx, 2EB8h`).
//
// The recode's map of the retail predicates (s1, ruled by main):
//  - the vacant flag cell+0x28 bit 4 (vt+0xDC 0x527520; setter vt+0xD8
//    0x5274F0 forces 1 on a Lot): a type-1 Lot that hosts no premises. Every
//    occupier install clears the bit on a non-Lot (0x525710 L690), so a
//    non-Lot cell is never both vacant and held by the human.
//  - occupancy vt+0x5C 0x61FB40 (types 1..10; parts forward to the master,
//    0x6B7A90): the master's gang binding (runner_gang, the tag-30 command),
//    a runner person of the human gang (tag 28 with +0x74 = the command), or
//    the human's premises. A racket marker is a tag-15 occupier: not held.
//  - knownness for a block-centre Lot (0x61F870 case 1, vt+0x90): retail's
//    holder install on a Lot (vt+0xAC = 0x525710, case 0x1E -> vt+0x94 =
//    0x5256E0) always reveals the Lot to its holder, so a held Lot counts as
//    known. (The recode's shut-raze path does not set that bit: a core
//    deviation filed as a note.)
#pragma once

#include <array>
#include <cstdint>
#include <vector>

namespace goc::core {
class CityGrid;
class World;
struct Entity;
struct NewspaperOrg;
}  // namespace goc::core

namespace goc::game {

// One retail site mask (data +0, width +4, height +8): a bit per fine cell.
// The recode keeps a byte per cell; 0x4125F0 (all zero) is empty().
struct SiteMask {
    int w = 0;
    int h = 0;
    std::vector<std::uint8_t> bits;

    void reset(int width, int height);
    bool test(int x, int y) const;   // 0x401CC1 (false off the grid)
    void set(int x, int y);          // 0x405420
    void clear(int x, int y);        // 0x40200E
    bool empty() const;              // 0x4125F0
};

// The sub-object's masks this rule reads.
struct SetupSites {
    SiteMask ill;    // +0x10C: held vacant block-centre cells (illegal sites)
    SiteMask s1;     // +0x11C: held vacant other cells (size 1)
    SiteMask s3;     // +0x12C: size 3 (0x5AF9B0)
    SiteMask s8;     // +0x13C: size 8 (the ring)
    SiteMask s9;     // +0x14C: size 9 (the ring plus the centre)
    SiteMask held;   // +0x1DC: the human's occupied buildings, types 1..10
    SiteMask exp;    // +0x35C: the human's warehouses holding stock
    SiteMask buy;    // +0xFC: Buy Premises' sites (0x5AC3ED-0x5AC52E)
    // U8-INFER (.3): the Ground area pages' planes, the
    // page bitmaps 0x5B1D70 hands to 0x5AB150 (lit = what the click takes).
    // Each is a set of masters with their footprints (vt+0x70); the scans
    // run over every block's inner 3x3 (cols bx*5+1..+3, rows by*5+1..+3)
    // except Go To's, which runs the whole map.
    SiteMask adjust;   // +0x34C (page 5, 0x5ABB64-0x5ABD3D)
    SiteMask patrol;   // +0x16C (page 9, 0x5AC898-0x5ACACD)
    SiteMask ambush;   // +0x15C (page 23, 0x5AC5E9-0x5AC7DD)
    SiteMask go_to;    // +0x18C (page 12, 0x5ACB9E-0x5ACC18)
    SiteMask explore;  // +0x9C (page 10, 0x5AB69A-0x5AB7DC)
    // S37 (.3): the other planes 0x5AB220 reads for its strip
    // covers. Each arm builds its list (+0x564, count +0x560, zeroed at the
    // arm's start) with 0x5AFFC0, which adds a non-null entry once, and every
    // add follows the arm's own mask set, so a list count is 0 whenever its
    // mask is empty: each cover is "the mask is empty".
    SiteMask run;      // +0x19C (page 3, Run Business; 0x5ACCC5-0x5ACDEA)
    SiteMask collect;  // +0xBC (page 4, Collect Protection; 0x5AB8A5-0x5ABAFB)
    SiteMask guard;    // +0x1AC (page 8, Guard Business; 0x5ACE7F-0x5ACF88)
    SiteMask extort;   // +0xDC (page 15, Extort; 0x5ABDCC-0x5ABF14)
    // S40 (.1): +0x2AC (page 13, Bribe; 0x5AD... arm ending 0x5ADE8D,
    // pseudocode L2043-L2258). Not footprint-only: each hit sets the cell's own bit
    // (0x405420 on cell+4 / +5) and then, for types 1..10, its footprint (vt+0x70).
    SiteMask bribe;
    // (SETUP-MASK-DEFAULT): the panel's +0x2E08 after 0x5AAD00 ->
    // 0x411F60 (memset 0xFF over the plane): every cell's bit set. 0x542540
    // stages it for a row whose size class is not 1 / 3 / 8 / 9.
    SiteMask full;
    // (NIBBLES-40.2): the four page planes that read the cell's
    // +0x40 nibbles (vt+0xA0 = 0x527920). Each is a set of type 1..10 masters the human
    // does not hold (vt+0x5C), lit by the master's own terms (category vt+0x40 = 0x61F870,
    // the occupier vt+0xA8's marks and the nibble, knownness with vt+0x50 / vt+0x54) or by
    // a person on its occupant chain (cell+0x20), with the footprint (vt+0x70):
    SiteMask smash;        // +0xEC  (pages 18 / 20 / 21 Smash Up / Torch / Bomb; 0x5ABFE5-0x5AC328)
    SiteMask assault;      // +0x1BC (page 19 Assault; 0x5AD059-0x5AD427)
    SiteMask intimidate;   // +0x1CC (page 14 Intimidate; 0x5AD4F2-0x5AD7DD)
    SiteMask kill;         // +0x31C (page 22 Kill; 0x5AED89-0x5AF177)
};

// 0x5B05E0: (fc, fr)'s block, or a block up to two away in a row / column or
// one away diagonally, is in the human command's +0x54C block mask (the
// recode's per-block claim byte, CityGrid::block_claims). Retail's edge
// guards are kept as written (block column / row 0 is never a neighbour).
bool buy_block_reach(const core::CityGrid& grid, int human, int fc, int fr);

// vt+0x5C (0x61FB40) on the cell at (x, y): types 1..10, read through the
// master for a part cell.
bool cell_held_by(const core::CityGrid& grid, const std::vector<core::Entity>& ents,
                  int x, int y, int human);
// vt+0x40 (0x61F870) == 2 AND vt+0x5C: the cell enters +0x10C / +0x11C.
bool cell_vacant_held(const core::CityGrid& grid, const std::vector<core::Entity>& ents,
                      int x, int y, int human);

// 0x5AB500's planes for the human gang (the tail 0x5AF5E0-0x5AF8C7, then
// 0x5AF9B0, and the U8-INFER page planes). Empty masks when there is no human
// gang. `walk_quads` = the city+0x1220 quadrant rows 0x609060 reads (the
// MovementSystem's walk_quad_rows, 94 shapes); null leaves Go To's plane
// empty.
// `orgs` = the city+0x44 newspaper orgs the Bribe arm walks (null: none).
SetupSites build_setup_sites(const core::CityGrid& grid,
                             const std::vector<core::Entity>& ents, int human,
                             const std::array<std::uint8_t, 94>* walk_quads = nullptr,
                             const std::vector<core::NewspaperOrg>* orgs = nullptr);

// U8-INFER: the snapshot plane of a Ground area page's kind (Adjust
// Protection 0x05, Patrol 0x0E, Ambush 0x17, Go To 0x00, Explore 0x0C; S37:
// Collect Protection 0x07, page 4's +0xBC; S40: Run Business 0x02, page 3's
// +0x19C, and Guard Business 0x01, page 8's +0x1AC); nullptr for every other kind.
const SiteMask* ground_page_plane(const SetupSites& s, int kind);

// (NIBBLES-40): the plane 0x5B1D70 hands to 0x5AB150 for a target page that reads
// the +0x40 nibbles: Smash Up 0x1B / Torch 0x1C / Bomb 0x19 -> +0xEC, Assault 0x18 ->
// +0x1BC, Intimidate 0x13 -> +0x1CC, Kill 0x1A -> +0x31C; nullptr for every other kind.
const SiteMask* target_page_plane(const SetupSites& s, int kind);

// 0x5AB220's outputs this rule owns.
struct StripCover {
    bool setup_covered = true;    // sub+0x36D == 2 (item 1)
    bool export_covered = true;   // sub+0x371 == 2 (item 5)
    // UI-SETUP-B (4) (.4; 0x5AB25E-0x5AB271): item 0 Buy is 2 when
    // the +0xFC mask is empty AND its list count sub+0x58C is 0. The count is
    // the Buy arm's own list (+0x560 is zeroed at 0x5AC3D7 and gets one entry
    // per master the arm sets, 0x5AC4ED-0x5AC500), so it is 0 exactly when the
    // mask is empty.
    bool buy_covered = true;
    // S37 (.3): the rest of 0x5AB220. The state bytes are eight per
    // category (sub+0x36C + 8 * cat + item); each is 2 when its plane is
    // empty and its list count is 0 (the count follows the mask, above):
    //  - cat 0: item 2 Run sub+0x36E (+0x19C / +0x5AC, 0x5AB2BA-0x5AB2EB),
    //    item 3 Collect +0x36F (+0xBC / +0x574, 0x5AB2F2-0x5AB314), item 4
    //    Adjust +0x370 (+0x34C / +0x61C, 0x5AB31B-0x5AB33D); item 6 Donate
    //    +0x372 is 0;
    //  - cat 1: item 0 Guard +0x374 (+0x1AC / +0x5B4, 0x5AB34F-0x5AB383),
    //    item 1 Patrol +0x375 (+0x16C / +0x59C, 0x5AB386-0x5AB3A8), item 2
    //    Explore +0x376 (+0x9C / +0x56C, 0x5AB3AF-0x5AB3D1); Recruit and Go to
    //    (+0x377 / +0x378) are 0;
    //  - cat 2: item 1 +0x37D reads +0xDC / +0x57C (0x5AB416-0x5AB438), the
    //    plane 0x5B1D70 hands to page 15 (Extort), so the Intimidate face is
    //    covered by Extort's plane (retail as read). Extort +0x37E and Raid
    //    +0x37F are 0. Kidnap +0x380 is 2 when 0x46B540 (the net in-game flag,
    //    world+0x170) is set, which single player never sets.
    //    S40: item 0 Bribe +0x37C (+0x2AC / +0x5D4, 0x5AB3DA-0x5AB408) reads
    //    the Bribe plane (SetupSites::bribe). Every newspaper org of city+0x44
    //    lights it, so in a city with one (every stock scene has four) Bribe is
    //    never covered;
    //  - cat 3: every byte is 0.
    bool run_covered = true;
    bool collect_covered = true;
    bool adjust_covered = true;
    bool guard_covered = true;
    bool patrol_covered = true;
    bool explore_covered = true;
    bool intimidate_covered = true;   // +0x37D, from the +0xDC (Extort) plane
    bool bribe_covered = true;        // +0x37C, from the +0x2AC (Bribe) plane
    int size_cap = 0;             // HUD+0x3148 (panel +12616)
    bool illegal = false;         // HUD+0x314C (panel +12620)
};
StripCover strip_cover_of(const SetupSites& s);

// The Business strip (category 0) items this rule covers: 0 Buy, 1 Set Up,
// 2 Run, 3 Collect, 4 Adjust, 5 Export; the Personnel strip (category 1):
// 0 Guard, 1 Patrol, 2 Explore; Minor Crimes (category 2): 0 Bribe, 1 Intimidate.
inline constexpr int kStripItemBuy = 0;
inline constexpr int kStripItemSetUp = 1;
inline constexpr int kStripItemRun = 2;
inline constexpr int kStripItemCollect = 3;
inline constexpr int kStripItemAdjust = 4;
inline constexpr int kStripItemExport = 5;
inline constexpr int kStripItemGuard = 0;
inline constexpr int kStripItemPatrol = 1;
inline constexpr int kStripItemExplore = 2;
inline constexpr int kStripItemBribe = 0;
inline constexpr int kStripItemIntimidate = 1;
bool strip_item_covered(const StripCover& c, int cat, int item);

// 0x542540 -> 0x5AAE30: the picker row's site mask. A legal row takes its
// size class's mask (1 / 3 / 8 / 9; any other size: `full`, 0x5AAD00 ->
// 0x411F60 sets every bit); an illegal row (mode 2) then takes +0x10C.
const SiteMask* setup_row_mask(const SetupSites& s, int mode, int size);

// 0x69DAB0: the front of an illegal site at (fc, fr), the neighbour the
// premises sits "Behind". The eight neighbours in retail's order (N, NE, E,
// SE, S, SW, W, NW = bits 1..0x80) that pass vt+0x5C; with exactly one of
// them, or exactly one type 3 / 9 master among them, the highest set bit wins
// (the 0x69DAB0 cascade; 0x69D920 maps it to the cell). With several, retail
// opens a chooser (0x69DAB0 else-arm, buttons 199 / 200, 0x69DF70): REDUCTION
// (named, main's ruling), the first passing neighbour in scan order. False
// when none passes.
bool setup_front(const core::CityGrid& grid, const std::vector<core::Entity>& ents,
                 int human, int fc, int fr, int* out_fc, int* out_fr);

// Once per planning phase: the snapshot the strip and the card read. Retail
// rebuilds the HUD every week, so the snapshot is keyed on the
// world week; the book drops it with the session (reset_session).
struct StripCoverCache {
    bool valid = false;
    std::uint32_t week = 0;
    SetupSites sites;
    StripCover cover;

    // The snapshot for the world's current week (built on the first read).
    const StripCover& refresh(const core::World& w);
    void invalidate() { valid = false; }
    // 0x5B9C00 case 2 (@0x5BA250): a booked Set Up at a block centre drops
    // that centre's +0x10C bit. The cover is not re-run (0x5AB220 is not
    // called again).
    void note_setup_booked(int fc, int fr);
};

}  // namespace goc::game
