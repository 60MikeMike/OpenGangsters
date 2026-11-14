#include "game/ui/book/objectives_page.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <sstream>
#include <vector>

#include "core/sim/world.h"
#include "game/cell_info.h"
#include "game/world_queries.h"
#include "present/views/gang_text.h"

namespace goc::game::ui::book {

using assets::Rgba;

std::string ObjectivesPage::briefing() const {
    const core::VictoryInfo& vic = bx_.app.world.victory();
    // Briefing tail (city[8630]): the scenario's own text, else the
    // manifest description (the loader-tail overwrite).
    std::string brief = vic.briefing;
    if (brief.empty() && manifest_) {
        if (const data::ScenarioEntry* me = manifest_->by_stem(scene_name_))
            brief = me->description;
    }
    // QA7-05: retail data ships the authored placeholder "XXX" where a
    // victory target belongs ("...control XXX blocks.", Tutorial1/2 §25)
    // and never substitutes it. Fix at DISPLAY time — the data stays
    // retail-authentic on disk. Adjudicated against the authored blocks:
    // every tutorial/scene .dat is type 0 with target_blocks 0 (probe over
    // all §25 blocks), and a type-0 game has NO territory win (§3.3/§3.7 —
    // elimination only), so when no real target exists the dead
    // "..., or ... control XXX blocks" clause is excised instead of printing
    // a number the engine would never score.
    if (vic.target_blocks > 0) {
        const std::string tgt = std::to_string(vic.target_blocks);
        for (std::size_t xp = brief.find("XXX"); xp != std::string::npos;
             xp = brief.find("XXX", xp + tgt.size()))
            brief.replace(xp, 3, tgt);
    } else {
        static const std::string kDeadClause =
            ", or be the first Gang Leader to control XXX blocks";
        const std::size_t dp = brief.find(kDeadClause);
        if (dp != std::string::npos) brief.erase(dp, kDeadClause.size());
    }
    return brief;
}

void ObjectivesPage::draw_at(const BookPaint& p, int x0, int y0, int wrap_w,
                             int max_y) const {
    const core::World& world = bx_.app.world;
    const auto& ui_font = bx_.app.assets.ui_font;
    const PageSpace& ps = p.ps;
    // The strings carry no colour code before the standings: all
    // default ink, and no "OBJECTIVES" caption (no such string in the exe).
    const Rgba kInk = bx_.inks.ink;
    const core::VictoryInfo& vic = world.victory();
    // Word-wrap helper for the page column (page-space width).
    int oy = y0;
    const auto para = [&](const std::string& t, Rgba ink) {
        if (!ui_font) return;
        std::string line;
        std::istringstream iss(t);
        std::string word;
        while (iss >> word) {
            const std::string trial = line.empty() ? word : line + " " + word;
            if (ui_font->text_width(trial, ps.ts) > ps.W(wrap_w) &&
                !line.empty()) {
                if (oy <= max_y) p.text(x0, oy, line, ink);
                oy += 13;
                line = word;
            } else {
                line = trial;
            }
        }
        if (!line.empty()) {
            if (oy <= max_y) p.text(x0, oy, line, ink);
            oy += 13;
        }
        oy += 5;
    };
    // Header by type (the exact 0x704E30 strings).
    char hdr[128];
    switch (vic.type) {
        case 1:
            std::snprintf(hdr, sizeof(hdr),
                          "The first player to control %i blocks is "
                          "the winner.",
                          vic.target_blocks);
            para(hdr, kInk);
            para("Current territory:", kInk);
            break;
        case 2:
            std::snprintf(
                hdr, sizeof(hdr),
                "The first player to possess %s in assets "
                "is the winner.",
                format_money(static_cast<long long>(vic.target_assets))
                    .c_str());
            para(hdr, kInk);
            para("Current wealth:", kInk);
            break;
        case 3:
            std::snprintf(hdr, sizeof(hdr),
                          "The most powerful player at the end of %i "
                          "weeks is the winner.",
                          vic.target_weeks);
            para(hdr, kInk);
            para("Current power ratings:", kInk);
            break;
        default:
            para(!vic.briefing.empty()
                     ? "Scenarios"
                     : "You are playing a normal, full length game.",
                 kInk);
            para("Current power ratings:", kInk);
            break;
    }
    // Standings: value per gang by type; eliminated gangs skipped ((flags &
    // 0x38000000) == 0x10000000 in the original = the recode's !active).
    // The power rating is the graphs' percent series (0x440390:
    // the 0x6608E0 share), printed `%i%%`; the money formula was not it.
    struct Standing {
        std::size_t g;
        long long v;
    };
    std::vector<Standing> rows;
    for (std::size_t g = 0; g < world.gangs().size(); ++g) {
        if (!world.gangs()[g].active) continue;
        long long v = 0;
        if (vic.type == 1) {
            v = world.grid() ? world.grid()->claimed_blocks(static_cast<int>(g))
                             : 0;
        } else if (vic.type == 2) {
            v = world.gangs()[g].cash;
        } else {
            v = world.power_share(g);
        }
        rows.push_back({g, v});
    }
    // 0x704E30's pick loop: the highest first, the lower gang slot on a tie.
    std::stable_sort(rows.begin(), rows.end(),
                     [](const Standing& a, const Standing& b) { return a.v > b.v; });
    // One line per gang (formats 0x7BDE94 / 0x7BDF74 / 0x7BE054 /
    // 0x7BE144): `\2<colour>First "Nick" Last` + 14 x \1 + `: %i%%` (types 0, 3)
    // or `: %i` (1, 2). The colour runs to the line's end. Each \1 tabs to the
    // next 16 px column of its own count (0x6A29A0), so the value starts at
    // native x 224 or right after a longer name. It names the gang's leader,
    // and the colour is byte_7AF9FC[colour row] as a game.pal index.
    const auto& pal = bx_.app.assets.pal;
    const auto& all = world.entities().all();
    for (const Standing& r : rows) {
        if (oy > max_y) break;
        const core::GangDef& gd = world.gangs()[r.g];
        std::string name = gd.name;
        const std::uint32_t b1 = world.designated_boss_index1(r.g);
        std::string first, nick, sur;
        if (b1 != 0 && b1 <= all.size() &&
            bx_.wq.person_triple(all[b1 - 1], first, nick, sur))
            name = first + " \"" + nick + "\" " + sur;
        const Rgba ink =
            pal ? (*pal)[present::kGangTextPalIndex[gd.colour_index & 3]] : kInk;
        p.text(x0, oy, name, ink);
        if (ui_font) {
            const int tab = ps.hi ? static_cast<int>(224 * ps.s) : ps.W(224);
            const std::string val = ": " + std::to_string(r.v) +
                                    (vic.type == 0 || vic.type == 3 ? "%" : "");
            ui_font->draw(p.out,
                          ps.X(x0) + std::max(ui_font->text_width(name, ps.ts), tab),
                          ps.Y(oy) + p.text_dy(), val, ink, ps.ts);
        }
        oy += 15;
    }
    oy += 8;
    const std::string brief = briefing();
    if (!brief.empty()) {
        // Manifest text carries '\n' newlines; wrap each line.
        std::string seg;
        for (char c : brief) {
            if (c == '\n') {
                if (!seg.empty()) para(seg, kInk);
                seg.clear();
            } else {
                seg.push_back(c);
            }
        }
        if (!seg.empty()) para(seg, kInk);
    }
}

}  // namespace goc::game::ui::book
