// Data\Constants.txt service — the 138 sequential tuning values the original
// loads into .data globals at every game-screen init (loader 0x72AED0; full
// file-order -> global -> consumer map in).
// Values are kept positionally (index == file order); the named accessors
// cover the wired consumers and fall back to the stock value when the file is
// absent (tests without an install, partial mods).
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace goc::data {

class GameConstants {
public:
    // File-order indices (names per the stock file's comments / the deep-RE
    // global map). Only the indices with wired consumers are enumerated;
    // everything else stays reachable through at().
    enum Index : std::size_t {
        kCiviliansInCity = 0,      // dword_902770 (2000)
        kJudges = 1,               // dword_9028E4 (12)
        kAttorneys = 2,            // dword_902764 (12)
        kInitialHoods = 3,         // (5, dead)
        kStartingExplosives = 4,   // (3)
        kStartingBusinesses = 5,   // (1, dead)
        kStartingVehicles = 6,     // (1)
        kStartingMoney = 7,        // (6000)
        kPoliceInCity = 8,         // dword_902804 (400)
        kFbiInCity = 9,            // dword_902760 (100)
        kOwnerFearRange = 10,      // (100)
        kOwnerFearBase = 11,       // (-20)
        kCivilianFearRange = 12,   // (100)
        kCivilianFearBase = 13,    // (-20)
        kHoodFearRange = 16,       // dword_902778 (128)
        kHoodFearBase = 17,        // dword_9026F4 (0)
        kMayorFearRange = 30,      // dword_902810 (128)
        kMayorFearBase = 31,       // dword_902740 (0)
        kOwnerHostilityRange = 36,   // (130)
        kOwnerHostilityBase = 37,    // (20)
        kCivilianHostilityRange = 38,  // (130)
        kCivilianHostilityBase = 39,   // (20)
        kHoodHostilityRange = 42,      // dword_902830 (256)
        kHoodHostilityBase = 43,       // dword_902B44 (0)
        kMayorHostilityRange = 56,     // dword_9027A0 (128)
        kMayorHostilityBase = 57,      // dword_902844 (128)
        kLoyaltyRange = 88,        // (192)
        kLoyaltyBase = 89,         // (64)
        kOwnerCaseBribeBase = 90,  // (500)
        kOwnerCaseBribeMult = 91,  // (500)
        kOwnerBribeBase = 92,      // (200)
        kOwnerBribeMult = 93,      // (300)
        kSnitchBribeBase = 94,     // (500)
        kSnitchBribeMult = 95,     // (4)
        kAttorneyCaseBribeBase = 96,   // (5000)
        kAttorneyCaseBribeMult = 97,   // (3000)
        kAttorneyBribeBase = 98,       // (2000)
        kAttorneyBribeMult = 99,       // (2000)
        kJudgeCaseBribeBase = 100,     // (10000)
        kJudgeCaseBribeMult = 101,     // (20000)
        kJudgeBribeBase = 102,         // (4000)
        kJudgeBribeMult = 103,         // (8000)
        kMayorBribeBase = 104,         // (10000)
        kMayorBribeMult = 105,         // (10000)
        kPeopleCaseBribeBase = 106,    // (1000)
        kPeopleCaseBribeMult = 107,    // (1000)
        kPeopleBribeBase = 108,        // (300)
        kPeopleBribeMult = 109,        // (300)
        kPoliceCaseBribeBase = 110,    // (2000)
        kPoliceCaseBribeMult = 111,    // (3000)
        kPoliceBribeBase = 112,        // (500)
        kPoliceBribeMult = 113,        // (500)
        kElectionMinBlocks = 120,  // dword_902894 (100) — entry gate
        kElectionCostDivisor = 121,  // dword_902814 (4) — weekly cost = LVsum/this
        kCourtSquealAdd = 122,     // (0) investigator squeal-test addition
        kCourtLoyaltyAdd = 123,    // (100)
        kCaseAgainstMult = 124,    // (1) verdict weighing
        kCaseForMult = 125,        // (1)
        kSplitLoyalty = 126,       // (192) weekly defection: loyalty vs this
        kSplitHostility = 127,     // (64)  hostility - fear vs this
        kMayorPolicePatrolDivisor = 134,  // dword_902B38 (1320)
        kRecruitIntelligenceAdd = 135,    // (40)
        kRecruitSizeAddAvg = 136,         // (36)
        kRecruitSizeAddHigh = 137,        // (45)
        kCount = 138,
    };

    // Parse decoded Constants text: 138 sequential int tokens (comments skip).
    static std::optional<GameConstants> parse(const std::string& text);
    // Load + XTX-decode Data\Constants.xtx (falls back to Constants.txt).
    static std::optional<GameConstants> load_from_dir(const std::string& data_dir);

    std::size_t size() const { return values_.size(); }
    // Value at file-order index i; `fallback` when the file was short (the
    // original's failed-read contract writes 0 — callers pass the stock value).
    std::int32_t at(std::size_t i, std::int32_t fallback = 0) const {
        return i < values_.size() ? values_[i] : fallback;
    }

private:
    std::vector<std::int32_t> values_;
};

// Stock-value helper: `c ? c->at(idx, stock) : stock` (nullptr = no file).
inline std::int32_t constant_or(const GameConstants* c, std::size_t idx,
                                std::int32_t stock) {
    return c ? c->at(idx, stock) : stock;
}

}  // namespace goc::data
