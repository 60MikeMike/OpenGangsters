// The ONE person display-identity seed chain (UX8-05, v0.13.87 + its noted
// follow-up): every surface that names a person derives from the SAME
// id-keyed Names.dat pick — World::telegram_from's From slot, the app's
// book/roster surfaces (person_name), and citygen's gang display names
// (GEN-NAMES: "<boss forename>'s team", 0x6CC190 L428-L452, off the identity
// bytes the roster roll gave him). Before this header existed, citygen
// rolled the gang surname on its own decor draw, so an AI/CLI boss's
// telegram identity and his gang's stripped-header surname could disagree.
// The fallback pool (no install / empty pools) is shared for the same
// reason: telegrams and gang headers agree even in rigs without Names.dat.
#pragma once

#include <cstdint>
#include <iterator>
#include <string>
#include <vector>

#include "core/entity/entity.h"
#include "data/names/names_dat.h"

namespace goc::core {

// The id-keyed display seed — the exact constant pair the UX8-05 wiring
// pinned (app person_name == World::telegram_from == citygen gang names).
inline std::uint32_t person_identity_seed(std::uint32_t entity_id) {
    return entity_id * 2654435761u + 12345u;
}

// Deterministic fallback identity (no Names.dat): the two-pool formula that
// lived in world.cpp's telegram-builder namespace — moved here verbatim so
// citygen shares it (same seed -> same name at every consumer).
inline std::string identity_fallback_name(std::uint32_t seed) {
    static const char* const kFirst[] = {
        "Tony",  "Frank",  "Vito",  "Salvatore", "Jimmy",  "Mickey", "Eddie",
        "Louie", "Rocco",  "Angelo", "Carmine",  "Paulie", "Sean",   "Otto",
        "Bruno", "Nathan", "Felix", "Maurice",   "Gus",    "Sidney"};
    static const char* const kLast[] = {
        "Moretti",  "Capella",   "Falcone", "Riley",     "Delgado", "Kowalski",
        "Marino",   "Bernstein", "Costa",   "Gallagher", "Romano",  "Weiss",
        "Lombardi", "Novak",     "Greco",   "Donnelly",  "Vitale",  "Kaminski"};
    return std::string(kFirst[(seed * 2246822519u) % std::size(kFirst)]) +
           " " + kLast[(seed * 3266489917u) % std::size(kLast)];
}

// The full "Fore Sur" display identity for a person entity id (Names.dat
// pick keyed on the id seed, else the shared fallback pool).
inline std::string person_display_name(const data::NamesDat* names,
                                       std::uint32_t entity_id) {
    const std::uint32_t seed = person_identity_seed(entity_id);
    std::string full;
    if (names) full = names->pick_full_name(seed, false);
    if (full.empty()) full = identity_fallback_name(seed);
    return full;
}

// T1: retail's forename getter, vt+0x70 on the person classes (0x5A3A10 /
// 0x461A90, both 0x406D5C -> 0x58DEC0(+0x3C, (+0x28 >> 1) & 0xF, 1, +0x28 & 1)): the cell
// groups[ethnic].{male | female}[first-name index], whole (a forename may hold a space,
// "Li Jian"). CHOICE: a person without a rolled identity (ethnic, first and surname bytes all
// 0: the generated city's persons outside its gang rosters, GEN-NAMES) or with an index
// outside the pools keeps the id-keyed display forename, cut at its first space.
inline std::string person_forename(const data::NamesDat* names, const Entity& e) {
    if (!e.name_first.empty() || !e.name_last.empty()) return e.name_first;   // G2B: +2036
    if (names && (e.ethnic != 0 || e.first_name != 0 || e.second_name != 0) &&
        e.ethnic < names->groups().size()) {
        const data::NameGroup& g = names->groups()[e.ethnic];
        const std::vector<std::string>& pool = e.gender == 2 ? g.female : g.male;
        if (e.first_name < pool.size() && !pool[e.first_name].empty())
            return pool[e.first_name];
    }
    std::string fore = person_display_name(names, e.id);
    const std::size_t sp = fore.find(' ');
    if (sp != std::string::npos) fore.resize(sp);
    return fore;
}

// T1: a person's name triple as retail's getters give it - vt+0x70 forename
// (0x461A90 / 0x5A3A10, case 1), vt+0x74 surname (0x461AC0 / 0x5A3A40: case 2,
// groups[ethnic].surname[+0x3D]) and the nickname 0x461AF0 (case 3, nicks[+0x70]); 0x58DEC0
// indexes the pools with no wrap. The lt / owner / hood vtables 0x77E848 / 0x77EF60 /
// 0x77EC80 carry 0x461A90 / 0x461AC0 at +0x70 / +0x74 (thunks 0x408918 / 0x40623F). The same
// CHOICE as person_forename: no identity bytes, or an index outside a pool, takes the id-keyed
// Names.dat pick for the whole triple (its forename up to the first space, the rest the
// surname, its own nickname lane). A generated city's gang rosters roll theirs (GEN-NAMES,
// 0x58DD20 in city_gen); its other persons are still such persons. false only without any
// name pools.
struct PersonName {
    std::string first, nick, sur;
};
inline bool person_name_parts(const data::NamesDat* names, const Entity& e, PersonName& out) {
    out = {};
    // G2B (W5.4 (a)): a command's own strings +2036 / +2064 / +2050 (vt+0x70 / +0x12C / +0x74).
    if (!e.name_first.empty() || !e.name_last.empty()) {
        out.first = e.name_first;
        out.nick = e.name_nick;
        out.sur = e.name_last;
        return true;
    }
    if (names && (e.ethnic != 0 || e.first_name != 0 || e.second_name != 0) &&
        e.ethnic < names->groups().size()) {
        const data::NameGroup& g = names->groups()[e.ethnic];
        const std::vector<std::string>& pool = e.gender == 2 ? g.female : g.male;
        if (e.first_name < pool.size() && e.second_name < g.surname.size() &&
            !pool[e.first_name].empty()) {
            out.first = pool[e.first_name];
            out.sur = g.surname[e.second_name];
            if (e.nick_name < names->nicknames().size())
                out.nick = names->nicknames()[e.nick_name];
            return true;
        }
    }
    if (!names) return false;
    const std::uint32_t seed = person_identity_seed(e.id);
    const std::string full = names->pick_full_name(seed, false);
    if (full.empty()) return false;
    const std::size_t sp = full.find(' ');
    out.first = full.substr(0, sp);
    out.sur = sp == std::string::npos ? std::string() : full.substr(sp + 1);
    out.nick = names->pick_nickname(seed);
    return true;
}

// "Fore Sur" for a person: the triple's forename and surname; without name pools the shared
// fallback pool off the id seed (as person_display_name).
inline std::string person_full_name(const data::NamesDat* names, const Entity& e) {
    PersonName n;
    if (person_name_parts(names, e, n) && !n.first.empty())
        return n.sur.empty() ? n.first : n.first + " " + n.sur;
    return person_display_name(names, e.id);
}

// The surname slot: everything after the FIRST space — the split rule the
// book cards and the telegram compose share (the forename doubles as the
// nickname). A single-token name IS the surname.
inline std::string identity_surname(const std::string& full) {
    const std::size_t sp = full.find(' ');
    return sp == std::string::npos ? full : full.substr(sp + 1);
}

}  // namespace goc::core
