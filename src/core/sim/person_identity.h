// The ONE person display-identity seed chain (UX8-05, v0.13.87 + its noted
// follow-up): every surface that names a person derives from the SAME
// id-keyed Names.dat pick — World::telegram_from's From slot, the app's
// book/roster surfaces (person_name), and citygen's gang display names
// ("<boss surname>'s Team": retail derives the gang name FROM
// the boss identity it just rolled). Before this header existed, citygen
// rolled the gang surname on its own decor draw, so an AI/CLI boss's
// telegram identity and his gang's stripped-header surname could disagree.
// The fallback pool (no install / empty pools) is shared for the same
// reason: telegrams and gang headers agree even in rigs without Names.dat.
#pragma once

#include <cstdint>
#include <iterator>
#include <string>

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

// The surname slot: everything after the FIRST space — the split rule the
// book cards and the telegram compose share (the forename doubles as the
// nickname). A single-token name IS the surname.
inline std::string identity_surname(const std::string& full) {
    const std::size_t sp = full.find(' ');
    return sp == std::string::npos ? full : full.substr(sp + 1);
}

}  // namespace goc::core
