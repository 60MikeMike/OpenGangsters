// The newspaper's section (inner-tab) stories that need the
// closed week's sim records: 0x596640's type-6 passes (rows b
// and h), with the shared text helpers of (the 0x596490
// recase, the 0x5955D0 location line and the generators' name forms).
// The politics / law rows that read live state (the race poll 0x599780,
// the 15..17 campaign stories, the race begin 0x59B7B0, the FBI dismissal
// 0x59B9C0, the crackdown 0x599520) are composed by the paper itself
// (game/ui/newspaper.cpp) — they need no saved record.
#include <cstdio>
#include <string>

#include "core/sim/business_rows.h"
#include "core/sim/person_identity.h"
#include "core/sim/world.h"

namespace goc::core {

namespace {

bool news_upper(unsigned char c) {
    return (c >= 0x41 && c <= 0x5A) || (c >= 0xC0 && c <= 0xD6) ||
           (c >= 0xD8 && c <= 0xDE);
}

// T1: the generators' name triple, 0x59A510 L87-118: vt+0x70 forename, vt+0x74
// surname and 0x406D5C(+0x70, .., 3, ..) the nickname (person_name_parts). Without name
// pools, the id-keyed fallback with the forename as the nickname, as before.
void news_name_triple(const data::NamesDat* names, const Entity& e, std::string& first,
                      std::string& nick, std::string& last) {
    PersonName pn;
    if (person_name_parts(names, e, pn) && !pn.first.empty()) {
        first = pn.first;
        nick = pn.nick.empty() ? pn.first : pn.nick;
        last = pn.sur;
        return;
    }
    const std::string full = person_display_name(names, e.id);
    const std::size_t sp = full.find(' ');
    first = sp == std::string::npos ? full : full.substr(0, sp);
    nick = first;
    last = identity_surname(full);
}

}  // namespace

// 0x596490, byte for byte: `lower` starts set, and is cleared when the
// first two chars are both capitals (the leading word keeps its capital).
// A capital is lowered while `lower` is set; otherwise it is kept and sets
// `lower`. Space / '.' / ',' / '-' clear `lower` (the next capital starts a
// word). Every other byte leaves it alone.
std::string World::news_recase(std::string s) {
    bool lower = true;
    if (s.size() > 1 && news_upper(static_cast<unsigned char>(s[0])) &&
        news_upper(static_cast<unsigned char>(s[1])))
        lower = false;
    for (char& ch : s) {
        const auto u = static_cast<unsigned char>(ch);
        if (news_upper(u)) {
            if (lower)
                ch = static_cast<char>(u + 32);
            else
                lower = true;
        } else if (ch == ' ' || ch == '.' || ch == ',' || ch == '-') {
            lower = false;
        }
    }
    return s;
}

// 0x5955D0: the street composer (0x70A8A0, the recode's
// telegram_location), the 0x596490 recase, then ONE case-sensitive
// "the " -> "at the " test (the second and third strncmp are
// dead copies of the first). The type-2 unknown-lot redirect to the
// linked tile is not modelled (the recode's street composer reads the
// cell's own block).
std::string World::news_location_l1(int fine_col, int fine_row) const {
    std::string s = news_recase(telegram_location(fine_col, fine_row));
    if (s.compare(0, 4, "the ") == 0) s = "at " + s;
    return s;
}

std::string World::news_person_name(std::uint32_t index1) const {
    const auto& all = entities_.all();
    if (index1 == 0 || index1 > all.size()) return std::string();
    const Entity& e = all[index1 - 1];
    // The gang command (0x43AB60 type 30: byte0 bit 7, the stored name
    // strings) prints his command triple, not upper-cased.
    for (std::size_t g = 0; g < 4; ++g)
        if (news_week_bosses_[g] == index1 ||
            (g < gang_boss_index1_.size() && gang_boss_index1_[g] == index1)) {
            std::string first, nick, last;
            if (index1 == news_authored_boss1_[g] &&
                !(news_boss_names_[g][0].empty() &&
                  news_boss_names_[g][2].empty())) {
                first = news_boss_names_[g][0];
                nick = news_boss_names_[g][1];
                last = news_boss_names_[g][2];
            } else {
                news_name_triple(names_, e, first, nick, last);   // T1: retail's getters
            }
            return first + " `" + nick + "' " + last;
        }
    std::string first, nick, last;   // T1: retail's getters (0x59A510 L87-118)
    news_name_triple(names_, e, first, nick, last);
    if (e.raw_tag == 28 || e.raw_tag == 29 || e.raw_tag == 31) {
        // detail+0xC bit 0x8000 set, byte0 >= 0: First `Nick' Last.
        return first + " `" + nick + "' " + last;
    }
    return last.empty() ? first : first + " " + last;   // "%s %s"
}

std::string World::news_command_display_name(std::size_t g) const {
    const std::uint32_t b1 =
        g < gang_boss_index1_.size() ? gang_boss_index1_[g] : 0;
    if (b1 != 0) return news_person_name(b1);
    return g < gangs_.size() ? gangs_[g].name : std::string();
}

// 0x596640 L265-304 / L377-398: if the week booked any type-6 record the
// header goes first, then pass 1 prints the command deaths (byte0 bit 7)
// and pass 2 the rest (its own header is guarded by the cat-6 count, so it
// never prints twice). Each line is 0x59A510's list item:
//   the death cell not a building (GetType outside 1..10):
//       "%s, killed in the incident %s"            (name, L1)
//   else by the record's cause char:
//       0 "%s, killed in the explosion %s %s"      (name, L2, L1)
//       1 "%s, killed in the fire %s %s"
//       2 "%s, killed in the incident %s %s"
// L2 = 0x5954E0(cell, style 2): the area-name table city+0x25EC, else the
// cell entity's vt+252 context line, still open. Recorded
// reduction: L2 prints empty (the retail wsprintf with an empty argument).
void World::run_weekly_news_deaths() {
    news_death_lines_.clear();
    const auto& book = telemetry_.wk_death_book;
    const auto& all = entities_.all();
    if (book.empty()) return;
    news_death_lines_.push_back(
        "The following people lost their lives in the previous week");
    const auto is_command = [&](std::uint32_t i1) {
        for (std::size_t g = 0; g < 4; ++g)
            if (news_week_bosses_[g] == i1) return true;
        return false;
    };
    char buf[400];
    for (const bool pass_commands : {true, false})
        for (const DeathNote& d : book) {
            if (d.index1 == 0 || d.index1 > all.size()) continue;
            if (is_command(d.index1) != pass_commands) continue;
            const Entity& e = all[d.index1 - 1];
            const std::string who = news_person_name(d.index1);
            const std::string l1 = news_location_l1(e.fine_col, e.fine_row);
            const std::string l2 = news_context_line(e.fine_col, e.fine_row, 2);
            const Cell* c = grid_ ? grid_->at(e.fine_col, e.fine_row) : nullptr;
            const int t = c ? static_cast<std::int8_t>(c->type) : 0;
            if (t < 1 || t >= 11) {
                std::snprintf(buf, sizeof(buf), "%s, killed in the incident %s",
                              who.c_str(), l1.c_str());
            } else {
                const char* fmt =
                    d.cause == 0   ? "%s, killed in the explosion %s %s"
                    : d.cause == 1 ? "%s, killed in the fire %s %s"
                                   : "%s, killed in the incident %s %s";
                std::snprintf(buf, sizeof(buf), fmt, who.c_str(), l2.c_str(),
                              l1.c_str());
            }
            news_death_lines_.push_back(buf);
        }
}

// 0x526A40 by cell type: 1 the empty-land row, 2 the illegal table (+84), 3
// the business kind (vt+300), 6 warehouse, 7 the charity row by sub-kind, 8
// the municipal row, 9 / 10 the residential rows. The file's five columns
// are the row name's mechanical forms. Not modelled: 0x5954E0's redirect of
// a type-2 cell the player does not know to its linked front tile.
std::string World::news_context_line(int fine_col, int fine_row,
                                     int style) const {
    if (!grid_ || fine_col < 0 || fine_row < 0) return {};
    const Cell* c = grid_->at(static_cast<std::uint32_t>(fine_col),
                              static_cast<std::uint32_t>(fine_row));
    if (!c) return {};
    if (c->master_col != 0xFFFF && c->master_row != 0xFFFF)
        if (const Cell* m = grid_->at(c->master_col, c->master_row)) c = m;
    const int t = static_cast<std::int8_t>(c->type);
    if (t < 1 || t >= 11) return {};
    if (!economics_) return {};
    const BusinessRows rows = BusinessRows::of(*economics_);
    const std::string name = rows.name_of(*economics_, rows.row_of(*grid_, *c));
    if (name.empty()) return {};
    switch (style) {
        case 0: {
            const char f = name[0];
            const bool an = f == 'A' || f == 'E' || f == 'I' || f == 'O' || f == 'U';
            return (an ? "An " : "A ") + name;
        }
        case 1: return "the " + name;
        case 2: return "at the " + name;
        case 3: return "of the " + name;
        case 4: return "on the " + name;
        default: return {};
    }
}

namespace {
std::string news_join(const std::string& l2, const std::string& l1) {
    return l2.empty() ? l1 : l2 + " " + l1;
}
std::string news_upper_text(std::string s) {
    for (char& ch : s) {
        const auto u = static_cast<unsigned char>(ch);
        if ((u >= 0x61 && u <= 0x7A) || (u >= 0xE0 && u <= 0xF6) ||
            (u >= 0xF8 && u != 0xFF))
            ch = static_cast<char>(u - 32);
    }
    return s;
}
}  // namespace

std::string World::news_crime_text(const CrimeEvent* crime) const {
    const char* const fallback = "crimes against the community";
    if (!crime) return fallback;
    const std::string l1 = news_location_l1(crime->col, crime->row);
    switch (crime->order_type) {
        case 0x19:
            return "the bombing " + news_join(news_context_line(crime->col, crime->row, 3), l1);
        case 0x1A: {
            const std::string who = news_story_name(crime->victim_index1);
            if (!who.empty()) return "the death of " + who;
            return fallback;
        }
        case 0x1C:
            return "an arson attack " + news_join(news_context_line(crime->col, crime->row, 4), l1);
        case 0x25: return "the alleged evasion of taxes";
        case 0x29: return "the alleged corruption of officials";
        default:
            if (crime->order_type >= 0x2C && crime->order_type <= 0x3A)
                return "illegal activities in contravention of the law";
            return fallback;
    }
}

// The generators' type-26..31 arm prints `First `Nick' Last`, every other
// person `First Last`.
std::string World::news_story_name(std::uint32_t index1) const {
    const auto& all = entities_.all();
    if (index1 == 0 || index1 > all.size()) return {};
    const Entity& e = all[index1 - 1];
    if (news_is_command(index1)) return news_person_name(index1);
    std::string first, nick, last;   // T1: retail's getters
    news_name_triple(names_, e, first, nick, last);
    if (e.raw_tag < 26 || e.raw_tag > 31) return last.empty() ? first : first + " " + last;
    return first + " `" + nick + "' " + last;
}

bool World::news_is_command(std::uint32_t index1) const {
    if (index1 == 0) return false;
    for (std::size_t g = 0; g < 4; ++g)
        if (news_week_bosses_[g] == index1 ||
            (g < gang_boss_index1_.size() && gang_boss_index1_[g] == index1))
            return true;
    return false;
}

// 0x5952B0: the type byte's noun. Gang persons whose identity the local gang
// does not know (0x461600) print as Man / Woman.
std::string World::news_person_type_name(std::uint32_t index1) const {
    const auto& all = entities_.all();
    if (index1 == 0 || index1 > all.size()) return {};
    const Entity& e = all[index1 - 1];
    int human = -1;
    for (std::size_t g = 0; g < gangs_.size() && g < 4; ++g)
        if (gangs_[g].human) { human = static_cast<int>(g); break; }
    if (news_is_command(index1)) return "Gang leader";
    const bool known = human >= 0 && e.identity_known_to(human);
    switch (e.raw_tag) {
        case 17: case 18: return "Policeman";
        case 19: case 20: return "FBI agent";
        case 21: return "Judge";
        case 22: return "Attorney";
        case 23: return e.gender == 2 ? "Business woman" : "Business man";
        case 24: return "Priest";
        case 25: return "Reporter";
        case 26: if (known) return "Accountant"; break;
        case 27: if (known) return "Lawyer"; break;
        case 28: case 29: case 31: if (known) return "Gangster"; break;
        case 30: return "Gang leader";
        case 32: return "Mayor";
        case 33: return "Police chief";
        case 34: return "FBI director";
        case 35: return "Editor";
        case 36: return "Informant";
        default: break;
    }
    return e.gender == 2 ? "Woman" : "Man";
}

// 0x596640 L233 (tips age), L290-304 (type 9 -> 0x5983D0), L305-318 (court
// cases with byte0 == 3 -> 0x5987A0), L516-580 (0x598140 per docket crime).
// Runs at the rollover's close; the arrest book clears with the rest of the
// event log (0x437D70).
void World::run_weekly_news_justice() {
    news_justice_lead_ = NewsLead{};
    news_justice_lead_.week = week_;
    news_law_lines_.clear();
    news_crime_lines_.clear();
    justice_.age_news_tips();
    const auto find_crime = [&](std::uint32_t serial) -> const CrimeEvent* {
        for (const CrimeEvent& c : justice_.crimes())
            if (c.serial == serial) return &c;
        return nullptr;
    };
    // Row c. A tip off (0x43B2E0 finds the crime on the tip list) words it
    // the other way round. A gang command into an empty slot leads.
    for (const JusticeSystem::NewsArrest& a : justice_.news_arrests()) {
        const CrimeEvent* crime = find_crime(a.crime_serial);
        const std::string who = news_story_name(a.person_index1);
        if (who.empty()) continue;
        const std::string what = news_crime_text(crime);
        if (crime && crime->tip_age != 0)
            news_law_lines_.push_back("Following a tip off concerning " + what +
                                      ", " + who + " was arrested");
        else
            news_law_lines_.push_back(who + " was arrested in connection with " +
                                      what);
        if (news_is_command(a.person_index1) && news_justice_lead_.empty() &&
            news_lead_.empty()) {
            news_justice_lead_.headline = "GANGLAND BOSS ARRESTED!";
            news_justice_lead_.subline = news_upper_text(who) +
                                         " TAKEN INTO CUSTODY ON \"TRUMPED UP\" CHARGES!";
            news_justice_lead_.subject_index1 = a.person_index1;
        }
    }
    justice_.news_arrests().clear();
    // Row d. 0x5987A0: one suspect prints the plain form; several print up
    // to ten names, each followed by ", " then the phrase and a full stop;
    // none prints only on a dropped case.
    for (const CourtCase& cc : justice_.court_cases()) {
        if (cc.state != 3) continue;
        const CrimeEvent* crime = find_crime(cc.crime_serial);
        if (!crime) continue;
        const std::size_t n = crime->suspects.size();
        if (n == 0 && cc.verdict != 3) continue;
        static const char* const kPhrase[4] = {
            "", " innocent! Jury declares not guilty of ", " found guilty of ",
            " case dropped regarding "};
        static const char* const kLead[4][2] = {
            {"", ""},
            {"CITY BENEFACTOR RELEASED!", " RELEASED AMID CLAIMS OF FALSE PROSECUTION!"},
            {"MOBSTER CONVICTED!", " SENT DOWN!"},
            {"MOBSTER CASE COLLAPSES!", " FREED!"}};
        if (cc.verdict < 1 || cc.verdict > 3) continue;
        const std::string what = news_crime_text(crime);
        std::string line;
        if (n == 0) {
            line = "Case dropped regarding " + what;
        } else if (n == 1) {
            line = news_story_name(crime->suspects[0]) + kPhrase[cc.verdict] + what;
        } else {
            for (std::size_t i = 0; i < n && i < 10; ++i)
                line += news_story_name(crime->suspects[i]) + ", ";
            line += kPhrase[cc.verdict] + what + ".";
        }
        news_law_lines_.push_back(line);
        if (news_justice_lead_.empty() && news_lead_.empty()) {
            for (const std::uint32_t s1 : crime->suspects)
                if (news_is_command(s1)) {
                    news_justice_lead_.headline = kLead[cc.verdict][0];
                    news_justice_lead_.subline =
                        news_upper_text(news_story_name(s1)) + kLead[cc.verdict][1];
                    break;
                }
        }
    }
    // Row k: the police docket, then the FBI docket; the decay gate leaves
    // exactly what the closing week filed.
    const auto& all = entities_.all();
    for (const std::uint8_t owner : {std::uint8_t{0}, std::uint8_t{1}})
        for (const CrimeEvent& c : justice_.crimes()) {
            if (c.owner != owner || c.decay == 0) continue;
            if (c.order_type != 25 && c.order_type != 26 && c.order_type != 28)
                continue;
            const bool dead = c.victim_index1 > 0 &&
                              c.victim_index1 <= all.size() &&
                              !all[c.victim_index1 - 1].alive;
            const std::string l1 = news_location_l1(c.col, c.row);
            const std::string l2 = news_context_line(c.col, c.row, 2);
            const std::string noun = news_person_type_name(c.victim_index1);
            if (c.order_type == 25) {
                news_crime_lines_.push_back(
                    dead ? noun + " dies in explosion " + l2 + ", " + l1
                         : "Bomb explodes " + news_join(l2, l1));
            } else if (c.order_type == 28) {
                news_crime_lines_.push_back(
                    dead ? noun + " dies in fire " + l2 + ", " + l1
                         : "Fire blazes " + l2);
            } else if (dead) {
                news_crime_lines_.push_back(
                    l2.empty() ? noun + " killed " + l1
                               : noun + " killed " + l2 + " " + l1);
            }
        }
}

}  // namespace goc::core
