#include "game/ui/newspaper.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <functional>
#include <optional>

#include "assets/heads/heads.h"
#include "core/sim/election.h"
#include "core/sim/world.h"
#include "game/app_assets.h"
#include "game/cell_info.h"
#include "game/news_seam.h"
#include "game/ui/book/book_faces.h"
#include "game/ui/book_tables.h"
#include "game/ui/desk_surround.h"
#include "game/ui/page_space.h"
#include "game/ui/scaled_blit.h"
#include "game/world_queries.h"

namespace goc::game::ui {

using assets::Rgba;

int Newspaper::masthead_pick(const std::vector<std::pair<int, int>>& press,
                             int hq_col, int hq_row, int blocks_w,
                             int blocks_h) {
    int cx = hq_col, cy = hq_row;   // no press office: the recode guard
    int best = -1;
    const std::size_t n = std::min<std::size_t>(press.size(), 10);
    for (std::size_t i = 0; i < n; ++i) {
        const int pc = 5 * press[i].first + 2, pr = 5 * press[i].second + 2;
        const double dx = 96.0 * (pc - hq_col), dy = 96.0 * (pr - hq_row);
        const int d = static_cast<int>(std::sqrt(dx * dx + dy * dy));
        if (best < 0 || d < best) {
            best = d;
            cx = pc;
            cy = pr;
        }
    }
    const bool east = cx >= 5 * blocks_w / 2;
    const bool south = cy >= 5 * blocks_h / 2;
    if (east) return south ? 3 : 2;
    return south ? 1 : 0;
}

const char* Newspaper::masthead(int& ear1, int& ear2) const {
    static constexpr const char* kNames[4] = {
        "New Temperance Post", "New Temperance Times",
        "New Temperance Herald", "New Temperance Tribune"};
    static constexpr int kEar[4] = {0, 1, 1, 0};   // the +15301 byte
    const core::World& world = app_.world;
    int hc = 0, hr = 0;
    for (const core::GangDef& g : world.gangs())
        if (g.human) { hc = g.hq_col; hr = g.hq_row; break; }
    // The newspaper blocks: the recode has no per-block content id; the
    // class-35 newspaper orgs sit one per newspaper POI block (#18), so
    // block = office cell / 5, deduped, row-major.
    std::vector<std::pair<int, int>> press;
    for (const core::NewspaperOrg& o : world.newspaper_orgs()) {
        if (o.office_col < 0 || o.office_row < 0) continue;
        const std::pair<int, int> b{o.office_col / 5, o.office_row / 5};
        if (std::find(press.begin(), press.end(), b) == press.end())
            press.push_back(b);
    }
    std::sort(press.begin(), press.end(), [](const auto& a, const auto& b) {
        return a.second != b.second ? a.second < b.second : a.first < b.first;
    });
    const int bw = world.grid() ? static_cast<int>(world.grid()->fine_width()) / 5 : 0;
    const int bh = world.grid() ? static_cast<int>(world.grid()->fine_height()) / 5 : 0;
    const int i = masthead_pick(press, hc, hr, bw, bh);
    ear1 = i;
    ear2 = kEar[i];
    return kNames[i];
}

const assets::Sprite* Newspaper::photo(std::uint32_t seed) {
    const auto& heads_cat = app_.assets.heads_cat;
    if (!heads_cat || heads_cat->heads().empty()) return nullptr;
    for (auto& [k, s] : photos_)
        if (k == seed) return s.w > 0 ? &s : nullptr;
    const auto& cats = heads_cat->categories();
    assets::Appearance a;
    const std::uint32_t eth =
        cats.empty() ? 0 : seed % static_cast<std::uint32_t>(cats.size());
    if (!cats.empty() && !cats[eth].male_heads.empty())
        a.head = cats[eth].male_heads[seed % cats[eth].male_heads.size()];
    else
        a.head = seed % static_cast<std::uint32_t>(heads_cat->heads().size());
    a.hair = seed / 7 % heads_cat->feat(a.head, 4);
    a.eyes = seed / 3 % heads_cat->feat(a.head, 3);
    a.mouth = seed / 5 % heads_cat->feat(a.head, 5);
    a.outfit_class = 6;
    a.seed = seed;
    photos_.emplace_back(seed, heads_cat->compose(a, 64, /*photo*/ true));
    if (photos_.size() > 24) photos_.erase(photos_.begin());
    const assets::Sprite& s = photos_.back().second;
    return s.w > 0 ? &s : nullptr;
}

// The three lead predicates live with the rollover's selection.
int Newspaper::crackdown_target() const {
    return app_.world.news_crackdown_target();
}
bool Newspaper::fbi_dismissal() const {
    return app_.world.news_fbi_dismissal();
}
int Newspaper::camp_lead_gang(const core::NewsDigest& d) {
    return core::World::news_camp_lead_gang(d);
}
// Front page (0x477910): text-only v1 records, or — when the lead story
// carries a person — the W19-4 PHOTO layout.
//
// The lead slot fills in 0x596640's program order, each
// generator only into an EMPTY slot (World::compose_front_page). Retail
// builds the paper once, so the printed lead is the rollover's frozen
// selection (World::news_front_page()); a paper with no rollover behind it
// (the opening paper, a pre-v55 load) composes from the digest, and so does
// the QA stage, whose digest the rollover never saw.
static Newspaper::Lead lead_of(const core::World& world,
                               const core::World::NewsLead& pick) {
    // Entity index1 -> the portrait seed formula the clip pages use.
    const auto seed_of_index1 = [&](std::uint32_t i1) -> std::uint32_t {
        if (i1 == 0 || i1 > world.entities().all().size()) return 0;
        return world.entities().all()[i1 - 1].id + 1;
    };
    Newspaper::Lead lead;
    lead.headline = pick.headline;
    lead.body = pick.subline;
    lead.photo_seed = seed_of_index1(pick.subject_index1);
    // A pre- save's lead may name a rolled recruitment-pool
    // candidate (LUCKY'S IN TOWN!, no entity); its name keys the portrait
    // seed. The sim no longer writes subject_name (World::NewsLead).
    if (lead.photo_seed == 0 && !pick.subject_name.empty())
        lead.photo_seed = book::name_seed(pick.subject_name);
    // 0x59D310 writes its eight photos into the grid slots
    // (+15348.. / +0x3C14..) unconditionally.
    for (std::uint32_t i1 : pick.photos)
        lead.grid_seeds.push_back(seed_of_index1(i1));
    return lead;
}

Newspaper::Lead Newspaper::front_page_lead(const core::NewsDigest& d) const {
    return lead_of(app_.world, app_.world.compose_front_page(d));
}

Newspaper::Lead Newspaper::printed_lead(const core::NewsDigest& d) const {
    const core::World::NewsLead& frozen = app_.world.news_front_page();
    if (frozen.empty() || &d != &app_.world.news_digest())
        return front_page_lead(d);
    return lead_of(app_.world, frozen);
}

// The six section pages print the lists 0x596640
// appends to with Press_AddNewsItem 0x59DE70 — no cap, no dedupe, no sort,
// print order = append order, and NO filler text (an empty section's tab
// is disabled). Section k = 1..6 reads cat {5,2,1,4,6,3}.
// Ported rows (the §5.2 letters, in program order inside each list):
//   cat 6 Deaths    b + h: World::news_death_lines() (built at the rollover
//                   off the closed week's type-6 book; cleared weekly,
//);
//   cat 3 Political a (the race poll 0x599780 phases 1..5 / the phase-6
//                   result), e (0x59AD30 enters / 0x59B270 bows out),
//                   f (0x59B7B0 race begin), i (0x599520 crackdown);
//   cat 2 Law       g (0x59B9C0 "FBI crackdown: officers dismissed");
//   cat 4 Charity   m (the priests' appeals, B8).
// Built l, n, p and q off OrderSystem's press book and
// c, d, k off the justice records at the rollover, and j off the press
// book's types 10 / 11. Not ported (no reachable producer):
// 16 / 18 (GoStraight / "I am back!").
std::vector<std::string> Newspaper::section_stories(
    int tab, const core::NewsDigest& d) const {
    const core::World& world = app_.world;
    std::vector<std::string> stories;
    switch (tab) {
    case 1: {   // Business Moves (cat 5): p (L975-988) then q (L989-1029).
        // . The L2 context line, style 1 (0x59A240 L53, L808): "the X".
        const auto l2 = [&](int col, int row) {
            return world.news_context_line(col, row, 1);
        };
        char buf[512];
        for (const auto& ev : world.news_closed_events()) {
            if (ev.type != 13 || world.news_press_masked(ev.col, ev.row)) continue;
            std::string who = world.news_command_display_name(ev.gang);
            std::snprintf(buf, sizeof(buf),
                          "%s, situated %s, was taken over following a "
                          "successful bid by %s",
                          l2(ev.col, ev.row).c_str(),
                          world.news_location_l1(ev.col, ev.row).c_str(),
                          who.c_str());
            if (buf[0] >= 'a' && buf[0] <= 'z')
                buf[0] = static_cast<char>(buf[0] - 32);   // 0x59A240 L83-91
            stories.push_back(buf);
        }
        for (const auto& ev : world.news_closed_events()) {
            if (ev.type != 14 || world.news_press_masked(ev.col, ev.row)) continue;
            // L998: only an owned lot (vt+0xA8 != 0) prints, its owner named.
            const core::Cell* c = world.grid() ? world.grid()->at(ev.col, ev.row)
                                               : nullptr;
            if (!c) continue;
            std::string owner;
            if (c->runner_entity != 0)
                owner = world.news_person_name(c->runner_entity);
            else if (c->runner_gang >= 0)
                owner = world.news_command_display_name(
                    static_cast<std::size_t>(c->runner_gang));
            if (owner.empty()) continue;
            std::snprintf(buf, sizeof(buf),
                          "%s completed construction this week %s %s",
                          owner.c_str(), l2(ev.col, ev.row).c_str(),
                          world.news_location_l1(ev.col, ev.row).c_str());
            stories.push_back(buf);
        }
        break;
    }
    case 3:   // Crimes (cat 1): k (L516-580).
        stories = world.news_crime_lines();
        break;
    case 4: {   // Charitable Acts (cat 4): n, then m below.
        // N (L619-743): the week's type-12 records summed per gang.
        {
            std::array<long long, 4> given{};
            for (const auto& ev : world.news_closed_events())
                if (ev.type == 12 && ev.gang < 4) given[ev.gang] += ev.amount;
            for (std::size_t g = 0; g < 4; ++g)
                if (given[g] != 0)
                    stories.push_back(
                        "Civic Leaders rejoice as " +
                        world.news_command_display_name(g) + " donates $" +
                        std::to_string(given[g]) + " to worthy causes");
        }
        // m, 0x596640 L1090-1182: every priest (type byte +10 == 24) in the
        // city person list; the 11x11 block window from (x/5 - 5, y/5 - 5)
        // clipped to the map; the integer mean of the block land value
        // (+0x68) < 40 posts the appeal, the district = the horizontal
        // street name city[1338 + y/5] recased (0x596490) with its first
        // letter upper-cased. Recorded reduction: retail reads the priest's
        // +0x70 / +0x72 cell words; the recode uses his live fine cell.
        const auto* grid = world.grid();
        if (!grid) break;
        const int bw = static_cast<int>(grid->width());
        const int bh = static_cast<int>(grid->height());
        const auto& sh = grid->street_names_horizontal();
        const auto& all = world.entities().all();
        for (std::size_t i = 0; i < all.size(); ++i) {
            const core::Entity& e = all[i];
            if (e.kind != core::EntityKind::Person || e.raw_tag != 24 ||
                !e.alive)
                continue;   // the dead leave the person list
            const int c0 = e.fine_col / 5 - 5;
            const int k = e.fine_row / 5;
            int sum = 0, n = 0;
            for (int r = k - 5; r < k + 6; ++r) {
                if (r < 0 || r >= bh) continue;
                for (int c = c0; c < c0 + 11; ++c) {
                    if (c < 0 || c >= bw) continue;
                    const core::Cell* bc = grid->at(
                        static_cast<std::uint32_t>(c * 5),
                        static_cast<std::uint32_t>(r * 5));
                    if (!bc) continue;
                    sum += bc->land_value;
                    ++n;
                }
            }
            if (n == 0 || sum / n >= 40) continue;
            std::string street =
                k >= 0 && static_cast<std::size_t>(k) < sh.size()
                    ? core::World::news_recase(sh[static_cast<std::size_t>(k)])
                    : std::string();
            if (!street.empty() && street[0] >= 'a' && street[0] <= 'z')
                street[0] = static_cast<char>(street[0] - 32);
            stories.push_back(
                world.news_person_name(static_cast<std::uint32_t>(i) + 1) +
                " appeals for funds to raise the quality of life around "
                "the district of " +
                street);
        }
        break;
    }
    case 2: {   // Law Enforcement (cat 2)
        // C + d (L290-318): arrests, then the week's verdicts.
        stories = world.news_law_lines();
        // g, 0x59B9C0: the four gangs' lawyers' employed-police books
        // (gang+1164 lawyer +216) summed; > 100 posts the dismissal.
        if (fbi_dismissal())
            stories.push_back("FBI crackdown: officers dismissed");
        // L (L582-605): the week's type-8 raid closures; the byte
        // set picks the "led away" string (double space, 0x7A2A74).
        for (const auto& ev : world.news_closed_events())
            if (ev.type == 8)
                stories.push_back(
                    (ev.flag ? std::string("F.B.I. raid closes down illegal operation  ")
                             : std::string("F.B.I. raid closes down illegal operation ")) +
                    world.news_location_l1(ev.col, ev.row) +
                    (ev.flag ? ". A person was led away for questioning" : ""));
        break;
    }
    case 5:   // Deaths (cat 6)
        stories = world.news_death_lines();
        break;
    case 6: {   // Political News (cat 3)
        const auto& pol = world.politics();
        // a, 0x599780: phases 1..5 with >= 2 candidates print the poll of
        // the two leaders (tallies sorted descending — the L295-404
        // exchange sort, swaps on strict <); phase 6 prints the result.
        if (pol.race_phase >= 1 && pol.race_phase <= 5) {
            struct Cand { std::uint32_t index1; std::int32_t tally; };
            std::vector<Cand> cands;
            const auto person_of = [&](int slot) -> std::uint32_t {
                if (slot == 1) {
                    if (pol.principal_a_index1 != 0)
                        return pol.principal_a_index1;
                    if (!pol.principal_a_is_mayor) return 0;
                    if (pol.mayor_gang >= 0)
                        return world.designated_boss_index1(
                            static_cast<std::size_t>(pol.mayor_gang));
                    return pol.mayor_person_index1;
                }
                if (slot == 2) return pol.principal_b_index1;
                const std::int8_t g =
                    pol.race_extras[static_cast<std::size_t>(slot - 3)];
                return g >= 0 ? world.designated_boss_index1(
                                    static_cast<std::size_t>(g))
                              : 0;
            };
            const int n = core::election::candidate_count(pol);
            for (int s = 1; s <= n && s <= 6; ++s)
                if (const std::uint32_t p = person_of(s))
                    cands.push_back(
                        {p, pol.tallies[static_cast<std::size_t>(s - 1)]});
            if (cands.size() > 1) {
                for (std::size_t i = 0; i < cands.size(); ++i)
                    for (std::size_t j = i + 1; j < cands.size(); ++j)
                        if (cands[i].tally < cands[j].tally)
                            std::swap(cands[i], cands[j]);
                const std::string a = world.news_person_name(cands[0].index1);
                const std::string b = world.news_person_name(cands[1].index1);
                if (cands[0].tally == cands[1].tally)
                    stories.push_back(a + " level with " + b);
                else
                    stories.push_back(
                        a + " " +
                        std::to_string(cands[0].tally - cands[1].tally) +
                        " points ahead of " + b + " in recent poll");
            }
        }
        const int mayor = pol.mayor_gang;
        if (d.election_result == 2) {
            std::string who =
                mayor >= 0 ? world.news_command_display_name(
                                 static_cast<std::size_t>(mayor))
                : d.mayor_person ? world.news_person_name(d.mayor_person)
                                 : std::string();
            stories.push_back("The mayor " + who + " has been re-elected!");
        } else if (d.election_result == 3 && d.result_person > 0) {
            stories.push_back("The new mayor, " +
                              world.news_person_name(d.result_person) +
                              ", was sworn in to office this week, in a "
                              "ceremony held at the City Hall");
        } else if (d.election_result == 1 && mayor >= 0) {
            stories.push_back("The new mayor, " +
                              world.news_command_display_name(
                                  static_cast<std::size_t>(mayor)) +
                              ", was sworn in to office this week, in a "
                              "ceremony held at the City Hall");
        }
        // e: the type-15 / type-17 records, gang order (city[127+g]).
        for (std::size_t g = 0; g < 4; ++g)
            if (d.camp_in & (1u << g))
                stories.push_back(   // 0x59AD30
                    world.news_command_display_name(g) +
                    " enters election race, declaring that the \"Time for "
                    "change is now\"");
        for (std::size_t g = 0; g < 4; ++g)
            if (d.camp_out & (1u << g))
                stories.push_back(   // 0x59B270
                    world.news_command_display_name(g) +
                    " bows out of election campaign");
        // f, 0x59B7B0 (gated on the race-begun flag city[2390]).
        if (d.race_begun == 2)
            stories.push_back(
                "Election called following the death of the mayor");
        else if (d.race_begun == 1)
            stories.push_back("End of term signals the run for office!");
        // i, 0x599520: the crackdown declaration names the
        // argmax-hostility gang's command; a tie posts no item.
        if (const int slam = crackdown_target(); slam >= 0)
            stories.push_back(
                "Mayor declares '" +
                world.news_command_display_name(
                    static_cast<std::size_t>(slam)) +
                " highlighted as prime target for immediate action'");
        // J (L450-515): types 10 / 11, the last record of each.
        {
            const core::OrderSystem::NewsEvent* police = nullptr;
            const core::OrderSystem::NewsEvent* fbi = nullptr;
            for (const auto& ev : world.news_closed_events()) {
                if (ev.type == 10) police = &ev;
                if (ev.type == 11) fbi = &ev;
            }
            if (police)
                stories.push_back("The new police chief, " + world.news_chief_name(police->amount) +
                                  ", was sworn in to office this week, in a ceremony held at the City Hall");
            if (fbi)
                stories.push_back("The new F.B.I. head, " + world.news_chief_name(fbi->amount) +
                                  ", was sworn in to office this week, in a ceremony held at the City Hall");
        }
        break;
    }
    default: break;
    }
    return stories;
}

// The 0x59E8A0 packer (L30-85): each page starts with one story (always
// taken); the next ones are joined with "\n\n" while the measured block
// stays within the columns record's 300 px; the first story that does not
// fit opens the next page. `height_of` measures a joined block (the
// SP_LEADER wrap at the record's 402 px width).
std::vector<std::vector<std::string>> Newspaper::pack_pages(
    const std::vector<std::string>& stories,
    const std::function<int(const std::vector<std::string>&)>& height_of,
    int max_h) {
    std::vector<std::vector<std::string>> pages;
    for (const std::string& s : stories) {
        if (!pages.empty()) {
            std::vector<std::string> trial = pages.back();
            trial.push_back(s);
            if (height_of(trial) <= max_h) {
                pages.back() = std::move(trial);
                continue;
            }
        }
        pages.push_back({s});
    }
    return pages;
}

namespace {

// Greedy word wrap at `width` (the CText set-width / measure pair
// 0x6A32A0/0x6A36C0 the original binds text blocks with).
std::vector<std::string> wrap_story(const SprFont& f, const std::string& text,
                                    int width, float scale) {
    std::vector<std::string> lines;
    std::string cur;
    std::size_t i = 0;
    while (i < text.size()) {
        std::size_t j = text.find(' ', i);
        if (j == std::string::npos) j = text.size();
        const std::string word = text.substr(i, j - i);
        if (!cur.empty() && f.text_width(cur + " " + word, scale) > width) {
            lines.push_back(cur);
            cur = word;
        } else {
            cur = cur.empty() ? word : cur + " " + word;
        }
        i = j + 1;
    }
    if (!cur.empty()) lines.push_back(cur);
    return lines;
}

// The paper's dual berths, 0x477910's records in the table
// 0x7A9B50 / 0x7AE840 (see also kBNewsFold / Prev / Next, newspaper.h).
constexpr B kBNewsEdgeL{0, 37, 0, 43};         // +0x3C News1 fr12
constexpr B kBNewsEdgeR{598, 45, 745, 48};     // +0x42 News1 fr13
constexpr B kBNewsEdgeB{21, 461, 57, 575};     // +0x48 News1 fr11
constexpr B kBNewsTitle{87, 45, 105, 60};      // +0x4E 470 / 586 wide
constexpr B kBNewsEar1{46, 51, 64, 68};        // +0x62 News1 fr0+
constexpr B kBNewsEar2{42, 82, 54, 100};       // +0x70 News1 fr4+
constexpr B kBNewsHead{41, 158, 50, 199};      // +0xE6 534 / 664 wide
constexpr B kBNewsBody{41, 201, 50, 249};      // +0xFA
constexpr B kBNewsHeadP{106, 158, 135, 199};   // +0x10E 468 / 579 wide
constexpr B kBNewsBodyP{106, 201, 135, 249};   // +0x122
constexpr B kBNewsPhoto{41, 158, 49, 202};     // +0x136
constexpr B kBNewsGrid[8] = {                  // +0x146
    {142, 258, 178, 330}, {229, 258, 288, 330},
    {316, 258, 398, 330}, {403, 258, 508, 330},
    {142, 370, 178, 470}, {229, 370, 288, 470},
    {316, 370, 398, 470}, {403, 370, 508, 470}};
constexpr short kNewsDividerX6 = 104, kNewsDividerX8 = 128;  // +0x140 News1 fr7
constexpr B kBNewsMark1L{33, 205, 44, 215};    // +0x166 News1 fr14
constexpr B kBNewsMark1R{509, 204, 637, 213};  // +0x16C News1 fr15
constexpr B kBNewsMark2L{33, 228, 44, 243};    // +0x172 News1 fr14
constexpr B kBNewsMark2R{509, 226, 637, 243};  // +0x178 News1 fr15
constexpr B kBNewsSecTitle{41, 45, 90, 60};    // +0x190
constexpr B kBNewsSecRule{48, 90, 56, 98};     // +0x1A4 News1 fr6
constexpr B kBNewsCol1{41, 163, 56, 196};      // +0x20C News1 fr6
constexpr B kBNewsCol2{37, 177, 45, 219};      // +0x212 News1 fr8
constexpr B kBNewsCol3{510, 178, 637, 220};    // +0x218 News1 fr9
constexpr B kBNewsCols{106, 177, 132, 216};    // +0x21E 402 / 501 x 300

}  // namespace

std::vector<std::vector<std::string>> Newspaper::section_pages(
    int tab, const core::NewsDigest& d) const {
    const auto& font = app_.assets.sp_leader;
    // The columns record +0x21E is 402 x 300 (640 set); stories join with
    // "\n\n" = one blank line between them.
    const auto height_of = [&](const std::vector<std::string>& page) {
        if (!font) return static_cast<int>(page.size());
        int lines = 0;
        for (const std::string& s : page)
            lines += static_cast<int>(wrap_story(*font, s, 402, 1.0f).size());
        lines += static_cast<int>(page.size()) - 1;
        return lines * font->line_height();
    };
    return pack_pages(section_stories(tab, d), height_of, font ? 300 : 1 << 20);
}

void Newspaper::draw(present::Framebuffer& out, int news_tab,
                     const core::NewsDigest& d, int news_sub) {
    const AppAssets& A = app_.assets;
    out.clear(Rgba{12, 10, 8, 255});
    const PageSpace ps = page_space(out.w, out.h);
    // The SP fonts are pre-rendered newsprint art (ink + anti-alias +
    // paper-texture tones baked in). They draw UNTINTED — a recolour turns
    // the light halo pixels into solid black blocks — and at the page's
    // fractional scale so glyphs track the art at any window size (integer
    // rounding drew 2x text over 1.5x art at 1280x720).
    // The art's scale, not the 640-to-800 text scale ts. Interface\640
    // and Interface\800 hold byte-identical SP fonts, 0x5FEDF0 loads the rung's copy
    // and the sprite blit does not stretch, so retail's newspaper text is the same
    // pixel size at 640 and at 800. The 800 table's wider columns take more words.
    const float TS = ps.s;
    const Rgba kNativeInk{0, 0, 0, 0};   // tint.a == 0 -> native colours
    // An authored record's width on the active rung; a distance
    // in font pixels; the text widgets' y bias (0x6298E0: `rec.y - 3` at 640).
    const auto rung_w = [&](int w6, int w8) {
        return static_cast<int>((ps.hi ? w8 : w6) * ps.s);
    };
    const auto font_px = [&](int n) { return static_cast<int>(n * TS); };
    const int text_dy = ps.hi ? 0 : -static_cast<int>(3.0f * ps.s);
    // W-D: the hi rung composes the 1024 desk scene (newspaper1024 — the
    // retail 1024 news presentation) or the 800 paper; content
    // sits at the rung's own authored berths (the 800 table is re-authored).
    if (ps.hi && A.desk1024_bmp) {
        draw_desk_surround(out, ps, A.desk1024_bmp);
    } else if (ps.hi && A.news8_bmp) {
        out.clear(Rgba{12, 10, 8, 255});
        draw_tile_scaled(out, A.news8_bmp->image, ps.X(0), ps.Y(0),
                         ps.W(640), ps.W(480));
    } else if (A.news_bmp) {
        out.clear(Rgba{12, 10, 8, 255});
        draw_tile_scaled(out, A.news_bmp->image, ps.X(0), ps.Y(0), ps.W(640),
                         ps.W(480));
    }
    // W-D: the hi-rung bank resolver for the paper's banks (their 800 twins;
    // a missing twin falls back).
    const auto bank_for = [&](const std::optional<assets::SpriteBank>& lo)
        -> const std::optional<assets::SpriteBank>& {
        if (!ps.hi) return lo;
        const std::optional<assets::SpriteBank>* tw = nullptr;
        if (&lo == &A.news_bank) tw = &A.mh_news;
        else if (&lo == &A.news1_bank) tw = &A.mh_news1;
        else if (&lo == &A.mg_ll) tw = &A.mh_ll;
        else if (&lo == &A.mg_lr) tw = &A.mh_lr;
        return (tw && tw->has_value()) ? *tw : lo;
    };
    // Retail's piece blit (0x629820 / 0x629870 -> 0x40658C) always
    // adds the frame's hotspot, at the rung's authored berth (BookPaint::
    // put_hotB's arithmetic).
    const auto put = [&](const std::optional<assets::SpriteBank>& b0,
                         std::size_t fr, const B& b) {
        const auto& bank = bank_for(b0);
        if (!bank || fr >= bank->size()) return;
        const goc::assets::Sprite& s = (*bank)[fr];
        if (s.w <= 0) return;
        const int sw = ps.hi ? static_cast<int>(s.w * ps.s) : ps.W(s.w);
        const int sh = ps.hi ? static_cast<int>(s.h * ps.s) : ps.W(s.h);
        draw_sprite_scaled(out, s, ps.BX(b) + static_cast<int>(s.hotspot_x * ps.s),
                           ps.BY(b) + static_cast<int>(s.hotspot_y * ps.s), sw, sh);
    };
    const auto& news_bank = A.news_bank;
    const auto& news1_bank = A.news1_bank;
    const auto& sp_title = A.sp_title;
    const auto& sp_headline = A.sp_headline;
    const auto& sp_leader = A.sp_leader;
    // The always-drawn head of 0x477910, in its order: page edges (+0x3C,
    // +0x48, +0x42), the two top tab strips, the corner fold, the top curl.
    put(news1_bank, 12, kBNewsEdgeL);
    put(news1_bank, 11, kBNewsEdgeB);
    put(news1_bank, 13, kBNewsEdgeR);
    // NEWSPAPER.bmp has no strips (sweep7_week4_paper_diplomacy.png
    // shows them). +0: the left strip's states are +14568, only ever zeroed
    // (0x5FC8F0 / 0x5FD8A0 / 0x602F90), so no left tab lights on the paper. +16:
    // LOBYTE(v17) = 1 forces right tab 0, the paper's own, lit (fr1, t4 offset 0).
    put(A.mg_ll, 0, kBTabL);
    put(A.mg_lr, 0, kBTabR);
    put(A.mg_lr, 1,
        B{static_cast<short>(kBTabR.x6 + kTabOffX6[0]), kTabOffY6,
          static_cast<short>(kBTabR.x8 + kTabOffX8[0]), kTabOffY8});
    put(news_bank, 27, kBNewsFold);
    put(A.mg_lr, 121, kBCurlTop);
    // 7 page tabs (ids 101-107): frame 3i (+1 active). menus P2-5:
    // the strip art orders the icons SECTIONS-FIRST (fr 0..17 = the six
    // kNewsSections icons in order: $, handcuffs, revolver, soup bowl,
    // obituary list, eagle) with the mini front-page icon LAST (fr 18..20)
    // - strip position != news_tab (0 = front page).
    const auto tab_of_pos = [](int pos) { return pos == 6 ? 0 : pos + 1; };
    // (0x594EA0 L22-24 + 0x59DB60): every section tab starts
    // disabled (state 2 = frame 3i+2) and only a section with stories is
    // enabled; the front page's tab is always live.
    for (int i = 0; i < 7; ++i) {
        const int t = tab_of_pos(i);
        const int state =
            news_tab == t ? 1
            : (t != 0 && section_stories(t, d).empty()) ? 2
                                                        : 0;
        put(news_bank, static_cast<std::size_t>(3 * i + state),
            news_tab_berth(i));
    }
    if (news_tab == 0) {
        // Masthead (TITLE font, rec +0x4E: (87,45) 470 wide) + ear art —
        // front page only; section pages print the section header in this
        // slot instead (§B.2 rec +0x190). The BMP's masthead band is blank
        // paper — the name is a text widget, not baked art.
        int ear1 = 0, ear2 = 0;
        const char* paper = masthead(ear1, ear2);
        if (sp_title) {
            const int tw = sp_title->text_width(paper, TS);
            sp_title->draw(out, ps.BX(kBNewsTitle) + (rung_w(470, 586) - tw) / 2,
                           ps.BY(kBNewsTitle) + text_dy, paper, kNativeInk, TS);
        }
        put(news1_bank, 0 + static_cast<std::size_t>(ear1), kBNewsEar1);
        put(news1_bank, 4 + static_cast<std::size_t>(ear2), kBNewsEar2);
    }

    // Greedy word wrap at a window-pixel width (the CText set-width / measure
    // pair 0x6A32A0/0x6A36C0 the original binds text blocks with).
    auto wrap_lines = [&](const SprFont& f, const std::string& text,
                          int wpx) {
        std::vector<std::string> lines;
        std::string cur;
        std::size_t i = 0;
        while (i < text.size()) {
            std::size_t j = text.find(' ', i);
            if (j == std::string::npos) j = text.size();
            const std::string word = text.substr(i, j - i);
            if (!cur.empty() && f.text_width(cur + " " + word, TS) > wpx) {
                lines.push_back(cur);
                cur = word;
            } else {
                cur = cur.empty() ? word : cur + " " + word;
            }
            i = j + 1;
        }
        if (!cur.empty()) lines.push_back(cur);
        return lines;
    };

    if (news_tab == 0) {
        // Front page (0x477910): text-only v1 records, or — when the lead
        // story carries a person — the W19-4 PHOTO layout (v2 records
        // +0x10E/+0x122 indented beside the hatless lead photo at rec
        // +0x136 = (41,158); spec §B.2/§B.4).
        // B23: no headline rule: 0x477910's front-page path never draws +0xE0, and
        // sweep7_week4_paper_diplomacy shows none.
        Lead lead = printed_lead(d);
        std::string& headline = lead.headline;
        const std::string& body = lead.body;
        // W19-4 photo layout switch (mgmt+0x3BCC semantics): a lead photo
        // shifts headline/body to the v2 records — x 106, width 468 — with
        // the 64x64 hatless portrait at (41,158).
        const assets::Sprite* lead_photo =
            lead.photo_seed ? photo(lead.photo_seed) : nullptr;
        const B& head_b = lead_photo ? kBNewsHeadP : kBNewsHead;
        const B& body_b = lead_photo ? kBNewsBodyP : kBNewsBody;
        const int text_w = lead_photo ? rung_w(468, 579) : rung_w(534, 664);
        if (lead_photo)
            draw_sprite_scaled(out, *lead_photo, ps.BX(kBNewsPhoto),
                               ps.BY(kBNewsPhoto), ps.W(64), ps.W(64));
        // (3): the headline and the lead body sit at their OWN records
        // (+0xE6 / +0x10E y 158, +0xFA / +0x122 y 201 — 0x477910 builds both
        // blocks from the table; nothing stacks the body under the headline's
        // measured height) and print centred in the block: the retail paper
        // centres both lines on x 308 = 41 + 534/2 (sweep7_week1_paper_
        // front.png: headline ink 42..572, sub-line 76..540). The text draw
        // 0x6298E0 lifts every block 3 px at 640 only.
        const auto centred_x = [&](const SprFont& f, const std::string& s) {
            return ps.BX(head_b) + (text_w - f.text_width(s, TS)) / 2;
        };
        // Lead body (§B.3): up to two 29-px lines. 0x596640's
        // +15468 state: 2 lines = state 1 (marks +0x166 / +0x16C), more = state
        // 2 (+0x172 / +0x178), truncated on line 2. (QA P2-4: the old
        // single-line cut chopped mid-sentence.) The marks draw under the
        // headline and the body, 0x477910 order.
        std::vector<std::string> lines;
        if (sp_leader) lines = wrap_lines(*sp_leader, body, text_w);
        if (lines.size() == 2) {
            put(news1_bank, 14, kBNewsMark1L);
            put(news1_bank, 15, kBNewsMark1R);
        } else if (lines.size() > 2) {
            put(news1_bank, 14, kBNewsMark2L);
            put(news1_bank, 15, kBNewsMark2R);
        }
        if (sp_headline) {
            // The block is one 50-px line (h 54): CText wraps the overflow
            // onto a second line the block clips — keep the first line.
            while (headline.find(' ') != std::string::npos &&
                   sp_headline->text_width(headline, TS) > text_w)
                headline.resize(headline.rfind(' '));
            sp_headline->draw(out, centred_x(*sp_headline, headline),
                              ps.BY(head_b) + text_dy, headline, kNativeInk,
                              TS);
        }
        // Rung-canvas units from here to the divider.
        const int body_y = ps.hi ? body_b.y8 : body_b.y6;
        int body_bottom = body_y;
        if (sp_leader) {
            const std::size_t shown = std::min<std::size_t>(2, lines.size());
            if (lines.size() > 2) {
                // Story runs past the lead block: trim beside line 2.
                std::string& l2 = lines[1];
                while (sp_leader->text_width(l2 + "..", TS) > text_w &&
                       l2.find(' ') != std::string::npos)
                    l2.resize(l2.rfind(' '));
                l2 += "..";
            }
            const int lh = sp_leader->line_height();
            for (std::size_t li = 0; li < shown; ++li)
                sp_leader->draw(
                    out, centred_x(*sp_leader, lines[li]),
                    ps.BY(body_b) + font_px(static_cast<int>(li) * lh) + text_dy,
                    lines[li], kNativeInk, TS);
            // The divider below sits at the block's measured bottom + 3
            // (0x477910 @0x477BFA: 0x6AF350 height + rec +0xFA y + 3).
            body_bottom = body_y + static_cast<int>(static_cast<int>(shown) *
                                                    lh * TS / ps.s);
        }
        // Keep the photo's footprint below a short body (the v1 body block
        // ends above the photo's 222 / 282 bottom when it wraps once).
        if (lead_photo) body_bottom = std::max(body_bottom, ps.hi ? 282 : 222);
        // W19-4 secondary photos (rec +0x146 grid, 4x2 at x 142/229/316/
        // 403, y 258/370): the week's casualties' hatless photos. Retail
        // draws the divider rule ONLY when the grid is empty
        // (mgmt+0x3C14[0]==0 — 0x477910 @0x477BFA/0x477C49).
        // VICTIMS OF HATE!'s eight photos own the grid when it leads.
        std::vector<std::uint32_t> grid = lead.grid_seeds;
        if (grid.empty())
            for (std::uint32_t id : d.dead_faces) grid.push_back(id + 1);
        if (!grid.empty()) {
            for (std::size_t i = 0; i < grid.size() && i < 8; ++i) {
                const assets::Sprite* pt = grid[i] ? photo(grid[i]) : nullptr;
                if (!pt) continue;
                draw_sprite_scaled(out, *pt, ps.BX(kBNewsGrid[i]),
                                   ps.BY(kBNewsGrid[i]), ps.W(64), ps.W(64));
            }
        } else {
            const short rule_y = static_cast<short>(body_bottom + 3);
            put(news1_bank, 7,
                B{kNewsDividerX6, rule_y, kNewsDividerX8, rule_y});   // divider rule
        }
    } else {
        // Section page: TITLE header in the masthead slot (rec +0x190
        // (41,45) 523 wide), rule + column furniture at the §B.2 records.
        const char* sec = kNewsSections[(news_tab - 1) % 6];
        if (sp_title)
            sp_title->draw(out, ps.BX(kBNewsSecTitle),
                           ps.BY(kBNewsSecTitle) + text_dy, sec, kNativeInk, TS);
        put(news1_bank, 6, kBNewsSecRule);  // section rule (rec +0x1A4)
        put(news1_bank, 6, kBNewsCol1);     // column furniture (+0x20C)
        put(news1_bank, 8, kBNewsCol2);     // (+0x212)
        put(news1_bank, 9, kBNewsCol3);     // (+0x218)
        // The columns block (rec +0x21E: (106,177) 402x300) shows
        // page[sub] of the 0x59E8A0 packing; stories join with "\n\n" (one
        // blank line). Recorded reduction: the rule from template +0x140
        // is not drawn.
        const auto pages = section_pages(news_tab, d);
        const int sub =
            pages.empty() ? 0
                          : std::clamp(news_sub, 0,
                                       static_cast<int>(pages.size()) - 1);
        if (sp_leader && !pages.empty()) {
            const int lh = sp_leader->line_height();
            int dy = 0;   // font pixels below the record's top
            bool first = true;
            for (const std::string& st :
                 pages[static_cast<std::size_t>(sub)]) {
                if (!first) dy += lh;
                first = false;
                for (const std::string& ln :
                     wrap_lines(*sp_leader, st, rung_w(402, 501))) {
                    if (dy + lh > 300) break;
                    sp_leader->draw(out, ps.BX(kBNewsCols),
                                    ps.BY(kBNewsCols) + font_px(dy) + text_dy,
                                    ln, kNativeInk, TS);
                    dy += lh;
                }
            }
        }
        // Nav arrows (records +0x238/+0x246; 0x59EB90 L54-60): 108 =
        // previous, state 0 when sub > 0 else 2; 109 = next, state 0 when
        // page[sub+1] exists else 2 (frames 21..23 / 24..26).
        const bool has_prev = sub > 0;
        const bool has_next = sub + 1 < static_cast<int>(pages.size());
        put(news_bank, has_prev ? 21 : 23, kBNewsPrev);
        put(news_bank, has_next ? 24 : 26, kBNewsNext);
    }
    // (2): the 1024 composition caps the paper with PAGEBOTTOM.spr
    // fr 0 (739x118: the paper's bottom with its column ends, the book
    // edge and the watch band) — 0x477910 LABEL_19 draws Save/Load table2
    // rec +0x41C when the screen is 1024, after every page's art. The 800
    // record (0x7AF078 + 0x41C = {25, 566, bank 28, fr 0}) is relative to
    // the (112,84) origin: on screen (137,650), the exact spot the strip
    // pixel-matches the newspaper1024.bmp desk. It hides the column art
    // (news1 fr 7, 509x384 at 800) that runs past the paper's bottom edge.
    if (ps.hi && A.desk1024_bmp && A.mh_pagebottom &&
        A.mh_pagebottom->size() > 0) {
        const goc::assets::Sprite& pb = (*A.mh_pagebottom)[0];
        if (pb.w > 0)
            draw_sprite_scaled(out, pb, ps.ox + static_cast<int>(25 * ps.s),
                               ps.oy + static_cast<int>(566 * ps.s),
                               static_cast<int>(pb.w * ps.s),
                               static_cast<int>(pb.h * ps.s));
    }
}

}  // namespace goc::game::ui
