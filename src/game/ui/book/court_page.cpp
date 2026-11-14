#include "game/ui/book/court_page.h"

#include <algorithm>
#include <string>
#include <vector>

#include "core/sim/world.h"
#include "game/world_queries.h"
#include "present/views/gang_text.h"

namespace goc::game::ui::book {

using goc::present::gang_text_colour;

// Right page 8 = the Most Wanted report (0x475DA0
// psL22-103) - up to six LieutRight1 fr4 cards at (387, 49+69i).
// The six persons are the city's weekly top-6 table
// city+0x1E4 (World::top_six, the 0x5C4C20 rebuild): the 0x6C7390 fill
// copies dword_7C0024[121..126] into the page model (+14756..+14776) and
// prints three widgets per card - forename "%s" (460, 58+69i), nickname
// "`%s'" (460, 73+69i) and surname "%s" (460, 89+69i) - all in the gang
// text colour byte_7AF9FC[row] (+14780+i; 3 for a person of no gang 0..3).
// Every gang's suspects show, not just the player's. Recorded reductions:
// the card portraits are not composed; the recode's Names.dat roll supplies
// the name triple (the gang card's convention; the designated boss prints
// his authored name, no nickname line).
std::vector<std::size_t> CourtPage::most_wanted() const {
    std::vector<std::size_t> rows;
    for (const std::uint32_t i1 : bx_.app.world.top_six())
        rows.push_back(static_cast<std::size_t>(i1) - 1);
    return rows;
}

void CourtPage::draw(const BookPaint& p) const {
    const core::World& world = bx_.app.world;
    const auto& all = world.entities().all();
    const auto& pal = *bx_.app.assets.pal;
    if (bx_.st.law_report != 0) return;   // the report is closed
    const std::vector<std::size_t> rows = most_wanted();
    const auto& names = bx_.app.assets.names_dat;
    for (std::size_t i = 0; i < rows.size(); ++i) {
        const int dy = 69 * static_cast<int>(i);
        p.put(bx_.app.assets.mg_lr1, 4, 387, 49 + dy);
        const auto& e = all[rows[i]];
        const assets::Rgba ink =
            (e.gang >= 0 && e.gang < 4)
                ? gang_text_colour(static_cast<std::size_t>(e.gang))
                : pal[3];
        std::string fore, nick, sur;
        const std::string boss = bx_.wq.designated_boss_name(rows[i]);
        if (!boss.empty()) {
            fore = boss;
            const std::size_t sp = boss.find(' ');
            if (sp != std::string::npos) {
                fore = boss.substr(0, sp);
                sur = boss.substr(sp + 1);
            }
        } else if (names) {
            const std::uint32_t nseed = e.id * 2654435761u + 12345u;
            const std::string full = names->pick_full_name(nseed, false);
            nick = names->pick_nickname(nseed);
            fore = full;
            const std::size_t sp = full.find(' ');
            if (sp != std::string::npos) {
                fore = full.substr(0, sp);
                sur = full.substr(sp + 1);
            }
        }
        if (!fore.empty()) p.text(460, 58 + dy, fore, ink);
        if (!nick.empty()) p.text(460, 73 + dy, "`" + nick + "'", ink);
        if (!sur.empty()) p.text(460, 89 + dy, sur, ink);
    }
}

}  // namespace goc::game::ui::book
