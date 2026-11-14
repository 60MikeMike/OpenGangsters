// The three W19-2 generation/combat tables (§9) — the last
// gameplay tables retail loads that the recode didn't:
//
//   Cart.xtx                 16 melee attack types x 4 reaction sections
//                            (loader 0x464A80 -> city+0x6F70; consumers
//                            0x5D2740/0x5D6B70: rows[section][rand % n])
//   Character Generation.xtx 18 hood archetypes x {weight, 11 x {min,range}}
//                            (loader 0x4F27D0 -> city+0x86EC; the person
//                            factories' apply 0x4F2730: weighted pick,
//                            INT for every person, the 10 skills for gang
//                            tags 28/29/31)
//   Hoods.xtx                40 predefined named hoods (inline loader
//                            0x650EE0 -> city+0x25E0; consumers: gang init
//                            0x6C1A40 + the weekly recruit refresh 0x661160;
//                            the +0x00 runtime used flag round-trips as the
//                            save section-4 hood_used bytes)
//
// All three are XTX-obfuscated int-token text; the parsers here read the
// token stream (comments stripped) exactly like the retail readers. Skill
// COLUMN ORDER is kept as the FILES author it (Organisation, Business,
// Firearms, Fists, Knives, Arson, Explosives, Intimidation, Driving,
// Stealth — CharGen and Hoods agree); the note maps that order
// onto the retail record permutation, which only matters for byte-layout
// fidelity, not for the recode's named accessors.
#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace goc::data {

// ---- Cart.xtx --------------------------------------------------------------
struct CartRow {
    std::uint8_t result = 0;         // reaction anim id 0..12
    std::uint8_t trigger_frame = 0;  // attacker anim frame the hit lands on
    std::uint8_t miss_turns = 0;     // defender turns skipped
    std::uint8_t damage = 0;         // wound points on this reaction row
};

struct CartAttackType {
    // File order: 0 nonHitBehind, 1 hitBehind, 2 nonHitFront, 3 hitFront.
    // (The retail in-memory record swaps slots 1/2; the recode keeps file
    // order and addresses sections through pick()'s hit/behind arguments.)
    std::array<std::vector<CartRow>, 4> sections;
};

class CartTable {
public:
    static std::optional<CartTable> parse(const std::string& text);
    static std::optional<CartTable> load(const std::string& path);

    std::size_t size() const { return types_.size(); }
    const CartAttackType& type(std::size_t i) const { return types_[i]; }

    // The retail row choice: rows[section][rand % n]; section by
    // hit/miss x attack-from-behind. Null when the section is empty.
    const CartRow* pick(std::size_t attack_type, bool hit, bool behind,
                        std::uint32_t rand_val) const;

    // Weapon-in-hand -> the attack-type candidate set (standing attacks;
    // the retail type selection rides the attack-anim picker, un-RE'd —
    // this grouping is by the file's own type labels): fists {1,2,5},
    // club/bat/crowbar {0,3,6}, knife {4,7}.
    static const std::vector<std::uint8_t>& weapon_types(int weapon_in_hand);

private:
    std::vector<CartAttackType> types_;
};

// ---- Character Generation.xtx ----------------------------------------------
struct CharGenRecord {
    int weight = 0;
    int int_min = 0, int_range = 0;   // Intelligence (every generated person)
    std::array<int, 10> skill_min{};  // file order (see header comment)
    std::array<int, 10> skill_range{};
};

class CharGenTable {
public:
    static std::optional<CharGenTable> parse(const std::string& text);
    static std::optional<CharGenTable> load(const std::string& path);

    std::size_t size() const { return recs_.size(); }
    const CharGenRecord& record(std::size_t i) const { return recs_[i]; }
    int total_weight() const { return total_weight_; }

    // 0x4F2730's weighted pick: v = rand % totalWeight, walk the records
    // subtracting weights until v < rec.weight.
    std::size_t pick_archetype(std::uint32_t rand_val) const;

    // File skill-column indexes for the recode's modeled channels.
    static constexpr int kOrganisation = 0;   // (+0xB5)
    static constexpr int kBusiness = 1;       // (+0xAF)
    static constexpr int kFirearms = 2;
    static constexpr int kIntimidation = 7;
    static constexpr int kStealth = 9;

private:
    std::vector<CharGenRecord> recs_;
    int total_weight_ = 0;
};

// ---- Hoods.xtx --------------------------------------------------------------
struct HoodRecord {
    std::uint8_t gender = 0;         // 0 male / 1 female
    std::uint8_t intelligence = 0;
    std::array<std::uint8_t, 10> skills{};   // file order (see header)
    std::uint8_t ethnic = 0;         // Names.dat group 0..14
    std::uint8_t first_idx = 0;      // male-forename index in the group
    std::uint8_t second_idx = 0;     // surname index in the group
    std::uint8_t nick_idx = 0;       // nickname-pool index
    std::uint8_t head = 0, hair = 0, eyes = 0, nose = 0, mouth = 0;
};

class HoodsTable {
public:
    static std::optional<HoodsTable> parse(const std::string& text);
    static std::optional<HoodsTable> load(const std::string& path);

    std::size_t size() const { return recs_.size(); }
    const HoodRecord& record(std::size_t i) const { return recs_[i]; }

    // The recode's modeled channels out of the file skill order.
    static constexpr int kOrganisation = 0;   // (+0xB5)
    static constexpr int kBusiness = 1;       // (+0xAF)
    static constexpr int kFirearms = 2;
    static constexpr int kIntimidation = 7;
    static constexpr int kStealth = 9;

private:
    std::vector<HoodRecord> recs_;
};

}  // namespace goc::data
