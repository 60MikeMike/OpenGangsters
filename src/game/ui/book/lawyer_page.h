// The lawyer page (left page mode 8; the Lawyer tab 702 =
// setMode(8,2) with a retained lawyer, (8,8) without one — 0x414BA0's guard).
// The order chips (Go Straight / Run for Office, Employ
// Police, the named-official bribe strip) plus
// the retained-counsel line. Every world write goes through SimCommands.
// The retail Reports strip (ids 719-724, LawyerLeft
// fr0 + lit fr2+i at the gang column berth) and its report bodies — Most
// Wanted (right page 8), Crimes (the +14820 sub-panel: five rows, the
// "Risk:" line and the Previous / Next Job Card pager 223 / 224 at the old
// BAIL / BRIBE berths), Legal Proceedings (the 0x6C7D50 lines + the
// in-court Judge / Attorney / person pager 226 / 227) — and the right-page
// crime-type picker strip 743-753 (Bribe .. Torch) the Crimes report reads.
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "game/ui/book/book_page.h"

namespace goc::core {
struct CrimeEvent;
class World;
}

namespace goc::game::ui::book {

// Recode widget ids (the recode's lawyer page surfaces).
// The former order chips live on the Orders column + job card.
inline constexpr int kLawOrderId0 = 729;         // + 0..3 (caps 331-334)
inline constexpr int kLawConfirmId = 736, kLawCancelId = 737;
inline constexpr int kLawSackId = 101, kLawKillId = 102, kLawPayId = 106;
inline constexpr int kLawTogReportsId = 118, kLawTogOrdersId = 119;
// Retail ids (table +5104 = 0x7A81F8 / +5108 = 0x7A8770).
inline constexpr int kLawReportId0 = 719;   // + report 0..5 (caps 478-483)
inline constexpr int kLawPrevId = 223, kLawNextId = 224;   // caps 317/318
inline constexpr int kLawPersPrevId = 226, kLawPersNextId = 227;
inline constexpr int kLawTypeId0 = 743;     // + crime type 0..10

// A lawyer is retained (gang+0x48C live): the setMode left-8 guard.
bool lawyer_retained(const core::World& w);

// The open report (+5324): the strip order.
enum LawReport : int {
    kLawRepNone = -1,
    kLawRepMostWanted = 0,
    kLawRepSquealers = 1,
    kLawRepCrimes = 2,
    kLawRepElection = 3,
    kLawRepLegal = 4,
    kLawRepPolice = 5,
};
inline constexpr int kLawTypes = 11;
// The strip's crime types (caps 342-352) as recode order kinds.
std::uint8_t law_type_order(int t);
int law_order_type(std::uint8_t order_type);   // -1 = not a strip type

// One Legal Proceedings record (0x6C7D50's r = panel+15040): state 0
// wanted / 1 arrested / 2 dropped / 3 in court; the agency by +9.
struct LegalCase {
    int state = 0;
    bool fbi = false;
    std::size_t person = 0;          // entity index
    std::uint8_t order_type = 0;
    std::uint32_t judge1 = 0, attorney1 = 0;
    int court_state = 0;             // case byte 0 (0 / 1 / 2 / 3)
    int verdict = 0;                 // case byte +3
    std::vector<std::size_t> people; // the case's persons (226 / 227)
};

class LawyerPage {
public:
    explicit LawyerPage(const BookContext& bx) : bx_(bx) {}

    // The Crimes report's records of strip type t (the human gang's open
    // crimes of that kind) / the Legal Proceedings records.
    std::vector<const core::CrimeEvent*> crimes_of_type(int t) const;
    std::vector<LegalCase> legal_cases() const;

    // Click precedence: the chips, the Reports strip, the
    // pagers, the right-page crime-type strip.
    void layout(const PageSpace& ps, WidgetList& wl) const;
    void draw(const BookPaint& p) const;
    void draw_card(const BookPaint& p) const;
    // The right pass's crime-type strip (0x471280 psL75-81): left 8 with
    // the Crimes report open, over whatever right page is up.
    void draw_type_strip(const BookPaint& p) const;

    // The book's face cache (the header portrait).
    void set_portrait(std::function<const assets::Sprite*(std::size_t)> f) {
        portrait_ = std::move(f);
    }

private:
    void confirm_order() const;
    std::function<const assets::Sprite*(std::size_t)> portrait_;
    void open_report(int rep) const;
    const BookContext& bx_;
};

}  // namespace goc::game::ui::book
