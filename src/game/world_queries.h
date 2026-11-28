// Read-only World queries for the app shell.
//
// The UI's lookups over the simulation — moved out of app.cpp's run() so
// they take `const core::World&` (compile-time purity: nothing here can
// write the sim) and so goc_tests can reach them. Behaviour is the app's
// verbatim (pinned by tests/test_world_queries.cpp on Scene1).
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "assets/pal/palette.h"
#include "core/sim/world.h"
#include "data/names/names_dat.h"
#include "data/xtx/xtx_tables.h"
#include "game/cell_info.h"
#include "game/hof.h"
#include "game/ui/verb_picker.h"

namespace goc::game {

class SprFont;

// ---- the human gang + the book roster ------------------------------------

// The player's gang: the FIRST gang flagged human, -1 when none. Every
// session-start path flags exactly one (scenario_load: i == detail.human;
// the generator: gang 0; GOCS saves rebuild the scene and never carry the
// flag), so first-match == last-match in every reachable state.
int human_gang_idx(const core::World& w);
// The same lookup with the per-gang-table fallback the book/HoF surfaces
// use: the human gang's slot, 0 when none.
std::size_t human_gang_slot(const core::World& w);

// The management-book roster (clip_rebuild_roster's query): the human
// gang's lieutenant list (U13: retail's gang +0xFC, 0x5FF5E0) - its live
// tag-28 persons less the section-15 records and the authored owners - in
// entity-store order, at most `cap` (the 8 roster tabs, ids 709-716). With
// no human gang the gang test runs against -1 exactly like the app's lookup
// did.
std::vector<std::size_t> gang_roster(const core::World& w,
                                     std::size_t cap = 8);

// ---- text helpers (no World) ----------------------------------------------

// Greedy word-wrap at 1x page px, measured with `font` (7 px per char
// without one).
std::vector<std::string> wrap_text(const SprFont* font,
                                   const std::string& text, int width);
// Orders-book verb hover caption: the Tooltips.dat row, else the table's
// fallback literal (ui/verb_picker.h).
std::string verb_caption(const ui::BookVerb& v,
                         const std::vector<std::string>& tooltips);
// The session leader display name the menu composes for a scenario start:
// first initial + surname ("L. Hothouse"), the bare surname without a
// forename (parity O7; the full nick form stays a menu/HoF surface).
std::string leader_initial_name(const std::string& first,
                                const std::string& last);

// ---- the business popup's gates + body ------------------------------------

// The Shut Down / Sell / Sack enable gates + their deny lines —
// ONE classifier feeding the draw states, the cursor states, the click
// denies AND the confirm booking (the shared-contract doctrine: the
// sim's World::disposal_gate IS the panel's enable, mirroring the retail
// populate disable rules, 0x6B10A0).
struct BizActionGates {
    bool shut_ok = false, sell_ok = false, sack_ok = false;
    const char* shut_deny = "";   // Retail refuses without text
    const char* sell_deny = "";
    const char* sack_deny = "No one of yours to sack here.";
    std::size_t manager = SIZE_MAX;
};
// One popup body row: text + ink.
struct BizLine {
    std::string text;
    assets::Rgba col;
};

// ---- the HoF scorer's inputs ------------------------------------
// HoF_ScoreAndWrite 0x667DA0's live reads for gang g: v58 = the claimed
// block count (0x6DEAE0), v59 = the gang's live members (the W19-3 count),
// v60 = the 0x6DD2A0 total-wealth rating (not the treasury), the
// +1236/+1240/+1244 weekly high-water bases, the crime composite and the
// +1232 kills.
HofLiveMetrics hof_live_metrics(const core::World& w, std::size_t g);
// The gang command's person id (retail cmd+64, the HoF record's +80): the
// designated boss's entity id; 0 = no boss.
std::uint32_t command_person_id(const core::World& w, std::size_t g);

// ---- the identity / place / order / business query layer -----------------
// Bound once per process to the live world (its order queues read through
// World's const orders() since) and the startup tables (Names.dat
// pools and the Economics table — both may be absent: the queries degrade
// exactly like the app's former lambdas).
class WorldQueries {
public:
    WorldQueries(const core::World& world, const data::NamesDat* names,
                 const data::EconomicsTable* econ)
        : w_(world), names_(names), econ_(econ) {}

    // -- person identity (UX8-05) --
    // Deterministic display name for a person entity (Names.dat pools; the
    // owner display uses the same roll). Empty when the pools are absent.
    std::string person_name(const core::Entity& e) const;
    const data::EconomicsTable* economics() const { return econ_; }
    // Forename, nickname, surname, the three rows of a person card.
    bool person_triple(const core::Entity& e, std::string& first, std::string& nick,
                       std::string& sur) const;
    // The two-part roll split into nick (forename) + surname.
    bool person_ident(const core::Entity& e, std::string& nick,
                      std::string& sur) const;
    // The authored display name when entity ent_idx IS a gang's designated
    // boss (empty otherwise), the citygen "'s Team" suffix stripped.
    std::string designated_boss_name(std::size_t ent_idx) const;
    // `"Nick" Surname` (the designated boss: his authored name).
    std::string person_nick_sur(std::size_t ent_idx) const;
    // `Rank "Nick" Surname` (the telegram-From form).
    std::string person_rank_name(std::size_t ent_idx) const;
    // The confirm-string name slot: person_nick_sur, else the roster label
    // ("Lieutenant N" / "Hood N" by the 1-based roster position).
    std::string member_label(std::size_t ent_idx,
                             const std::vector<std::size_t>& roster) const;

    // -- places --
    // Knownness-gated display name for a cell target: the business/master
    // kind name, "Unknown" for a masked venue, "" for plain ground.
    std::string cell_place_name(int fc, int fr) const;
    // The venue name when the cell has one, else the retail street-grammar
    // line (0x60C590; never raw cells — /U1).
    std::string place_label(int fc, int fr) const;
    // The Buy Premises purchase quote for a staged target (0 when the
    // target is outside the settlement contract).
    std::int32_t buy_quote_at(int fc, int fr) const;
    // U9.4: Donate's amount for a staged target (0x5B8920 L83-L100: +12612 =
    // 0x4038DC = 0x55EC80 on the target's cell, 1250 * (block LV >> 4) +
    // 2500); 0 off the grid.
    std::int32_t donate_quote_at(int fc, int fr) const;

    // -- orders --
    // person_order_status_text (0x68E120).
    std::string order_status_text(std::size_t ent_idx) const;
    // WATCH-STRIP-B: 0x68E120's line as retail builds it, for the
    // watch window's order band (no leading tab, no queued count; a hood shows
    // his squad leader's order). world_queries.cpp has the reductions.
    std::string order_band_text(std::size_t ent_idx) const;
    // The popup's order recipient: the book's selected roster unit when it
    // is a free field unit, else the first free one (tags 28/29/31).
    std::size_t popup_unit(const std::vector<std::size_t>& roster,
                           int roster_sel) const;
    // A live Person of the human gang (the drag verbs' payload re-check).
    bool live_member(std::size_t ent_idx) const;

    // -- the business popup (ownership / knownness split) --
    // The selected cell's MASTER cell (multi-tile shops).
    const core::Cell* biz_cell(int fc, int fr) const;
    // OURS: occupied by the player's gang (racket / runner / premises).
    bool biz_ours(const core::Cell* cc) const;
    // The +0x150 || +0x154 intel predicate: known to the player or ours.
    bool biz_known(const core::Cell* cc) const;
    // The cell's occupier-manager when he is OURS to pay (SIZE_MAX none).
    std::size_t biz_manager(int fc, int fr) const;
    BizActionGates biz_action_gates(int fc, int fr) const;
    // Body text rows in the original §1.9 order;
    // non-businesses wrap their one-liner at `wrap_width` with `font`.
    std::vector<BizLine> biz_body_lines(const CellInfo& info,
                                        const core::Cell* cell,
                                        const SprFont* font,
                                        int wrap_width) const;

private:
    // The cell's display name for an order line (the UX10-03 gate), "" none.
    std::string order_cell_name(std::uint16_t col, std::uint16_t row) const;

    const core::World& w_;
    const data::NamesDat* names_;
    const data::EconomicsTable* econ_;
};

}  // namespace goc::game
