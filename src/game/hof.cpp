#include "game/hof.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <cstring>

namespace goc::game {

namespace {
// The four ascending 21-entry threshold tables of HoF_ScoreAndWrite
// (0x667DA0), read from the pristine exe .data image at 0x7B9B28/0x7B9B80/
// 0x7B9BD8/0x7B9C30 (2026-07-12). Points per
// metric = count of entries <= value (0..20; the loop caps at 20).
//   blocks:   vs gang influence-block count (Gang_InfluenceBlockCount)
//   manpower: vs member count               (Gang_CountMembers)
//   wealth:   vs weekly-budget treasury $   (Gang_ComputeWeeklyBudget)
//   crime:    vs gang+1248 + gang+1264 + gang+1268 (composite counters,
//             unresolved in the recode's gang model - staged)
// NOTE table entry [15] of the wealth table is 121000 in the shipped exe
// (obviously authored as 1210000) - kept byte-exact, bug and all.
constexpr int kBlocksTable[21] = {10,  17,  30,  50,  76,   109,  148,
                                  194, 246, 305, 370, 442,  520,  605,
                                  696, 794, 898, 1009, 1126, 1250, 1380};
constexpr int kManpowerTable[21] = {10, 11, 13, 16, 20,  25,  31,
                                    38, 46, 55, 65, 76,  88,  101,
                                    115, 130, 146, 163, 181, 200, 220};
constexpr int kWealthTable[21] = {
    10000,  20000,  40000,  70000,  110000,  160000,  220000,
    290000, 370000, 460000, 560000, 670000,  790000,  920000,
    1060000, 121000, 1370000, 1540000, 1720000, 1910000, 2110000};
constexpr int kCrimeTable[21] = {2000,  2200,  2600,  3200,  4000,  5000,
                                 6200,  7600,  9200,  11000, 13000, 15200,
                                 17600, 20200, 23000, 26000, 29200, 32600,
                                 36200, 40000, 44000};

int table_points(const int (&table)[21], std::int64_t v) {
    int pts = 0;
    for (int t : table) {
        if (t > v) break;
        if (++pts >= 20) break;   // the 0x667DA0 cap
    }
    return pts;
}

void put_str(std::uint8_t* dst, const std::string& s, std::size_t cap) {
    std::memset(dst, 0, cap);
    const std::size_t n = std::min(s.size(), cap - 1);
    std::memcpy(dst, s.data(), n);
}

std::string get_str(const std::uint8_t* p, std::size_t cap) {
    std::size_t n = 0;
    while (n < cap && p[n]) ++n;
    return std::string(reinterpret_cast<const char*>(p), n);
}
}  // namespace

std::vector<HofRecord> hof_parse(const std::vector<std::uint8_t>& raw) {
    std::vector<HofRecord> out;
    for (std::size_t off = 0; off + kHofRecordSize <= raw.size() &&
                              out.size() < kHofRecords;
         off += kHofRecordSize) {
        HofRecord r;
        const std::uint8_t* p = raw.data() + off;
        std::memcpy(&r.score, p + 0, 4);
        std::memcpy(&r.territory, p + 4, 4);
        std::memcpy(&r.manpower, p + 8, 4);
        std::memcpy(&r.wealth, p + 12, 4);
        std::memcpy(&r.kills, p + 16, 4);
        r.first = get_str(p + 20, 14);
        r.last = get_str(p + 34, 14);   // +34 = LAST (CAUTION)
        r.nick = get_str(p + 48, 14);   // +48 = NICK
        r.gender = p[64];
        r.ethnic = p[65];
        r.occupation = p[72];
        std::memcpy(&r.face_bits, p + 76, 4);
        std::memcpy(&r.seed, p + 80, 4);
        std::memcpy(&r.career, p + 96, 4);
        std::uint32_t dflt = 0;
        std::memcpy(&dflt, p + 100, 4);
        r.is_default = dflt != 0;
        out.push_back(std::move(r));
    }
    return out;
}

std::vector<std::uint8_t> hof_serialize(const std::vector<HofRecord>& rows) {
    std::vector<std::uint8_t> raw(kHofRecords * kHofRecordSize, 0);
    for (std::size_t i = 0; i < kHofRecords && i < rows.size(); ++i) {
        const HofRecord& r = rows[i];
        std::uint8_t* p = raw.data() + i * kHofRecordSize;
        std::memcpy(p + 0, &r.score, 4);
        std::memcpy(p + 4, &r.territory, 4);
        std::memcpy(p + 8, &r.manpower, 4);
        std::memcpy(p + 12, &r.wealth, 4);
        std::memcpy(p + 16, &r.kills, 4);
        put_str(p + 20, r.first, 14);
        put_str(p + 34, r.last, 14);
        put_str(p + 48, r.nick, 14);
        p[64] = r.gender;
        p[65] = r.ethnic;
        p[72] = r.occupation;
        std::memcpy(p + 76, &r.face_bits, 4);
        std::memcpy(p + 80, &r.seed, 4);
        std::memcpy(p + 96, &r.career, 4);
        const std::uint32_t dflt = r.is_default ? 1u : 0u;
        std::memcpy(p + 100, &dflt, 4);
    }
    return raw;
}

std::optional<std::vector<HofRecord>> hof_defaults_from_hst(
    const std::string& text) {
    // 0x646FA0 reader: '#' comments run to end-of-line; blank lines skip.
    // NAME fields are whole lines (record 10's nick is "The Boss" — spaces
    // are part of the value); the two number rows split on whitespace.
    std::vector<std::string> lines;
    {
        std::string cur;
        for (std::size_t i = 0; i <= text.size(); ++i) {
            const char c = i < text.size() ? text[i] : '\n';
            if (c == '\n' || c == '\r') {
                // Trim + strip a trailing comment.
                const std::size_t hash = cur.find('#');
                if (hash != std::string::npos) cur.resize(hash);
                std::size_t a = 0, b = cur.size();
                while (a < b &&
                       std::isspace(static_cast<unsigned char>(cur[a])))
                    ++a;
                while (b > a &&
                       std::isspace(static_cast<unsigned char>(cur[b - 1])))
                    --b;
                if (b > a) lines.push_back(cur.substr(a, b - a));
                cur.clear();
            } else {
                cur.push_back(c);
            }
        }
    }
    std::size_t t = 0;
    const auto next_line = [&](std::string& v) -> bool {
        if (t >= lines.size()) return false;
        v = lines[t++];
        return true;
    };
    // Split a line into ints; false when any token is non-numeric.
    const auto line_ints = [&](std::vector<long>& out_v) -> bool {
        std::string l;
        if (!next_line(l)) return false;
        out_v.clear();
        std::size_t i = 0;
        while (i < l.size()) {
            while (i < l.size() &&
                   std::isspace(static_cast<unsigned char>(l[i])))
                ++i;
            if (i >= l.size()) break;
            std::size_t j = i;
            while (j < l.size() &&
                   !std::isspace(static_cast<unsigned char>(l[j])))
                ++j;
            char* end = nullptr;
            const std::string tokn = l.substr(i, j - i);
            const long v = std::strtol(tokn.c_str(), &end, 10);
            if (!end || *end != '\0') return false;
            out_v.push_back(v);
            i = j;
        }
        return !out_v.empty();
    };
    std::vector<long> nums;
    if (!line_ints(nums) || nums.size() != 1 || nums[0] <= 0)
        return std::nullopt;
    const long count = nums[0];
    std::vector<HofRecord> out;
    for (long e = 0; e < count && out.size() < kHofRecords; ++e) {
        HofRecord r;
        if (!next_line(r.first) || !next_line(r.last) || !next_line(r.nick))
            return std::nullopt;
        if (!line_ints(nums) || nums.size() != 5) return std::nullopt;
        const long score = nums[0], terr = nums[1], men = nums[2],
                   money = nums[3], kills = nums[4];
        if (!line_ints(nums) || nums.size() != 7) return std::nullopt;
        const long gender = nums[0], ethnic = nums[1], head = nums[2],
                   hair = nums[3], eyes = nums[4], nose = nums[5],
                   mouth = nums[6];
        r.score = static_cast<std::int32_t>(score);
        r.territory = static_cast<std::int32_t>(terr);
        r.manpower = static_cast<std::int32_t>(men);
        r.wealth = static_cast<std::int32_t>(money);
        r.kills = static_cast<std::int32_t>(kills);
        r.gender = static_cast<std::uint8_t>(gender);
        r.ethnic = static_cast<std::uint8_t>(ethnic);
        r.occupation = 30;             // gang leader
        r.seed = static_cast<std::uint32_t>(out.size());   // id = index
        r.is_default = true;
        // Face bits (packing) | 0x8000 forced.
        r.face_bits = static_cast<std::uint32_t>(
                          (head & 0x3F) | ((hair & 3) << 6) |
                          ((eyes & 7) << 8) | ((nose & 1) << 11) |
                          ((mouth & 7) << 12)) |
                      0x8000u;
        out.push_back(std::move(r));
    }
    if (out.size() < kHofRecords) return std::nullopt;
    return out;
}

int hof_score_points(std::int64_t territory, std::int64_t manpower,
                     std::int64_t wealth, std::int64_t crime) {
    int pts = table_points(kBlocksTable, territory) +
              table_points(kManpowerTable, manpower) +
              table_points(kWealthTable, wealth) +
              table_points(kCrimeTable, crime);
    return std::clamp(pts, 0, 100);
}

int hof_outcome_bonus(int outcome_code, int victory_type) {
    // 0x667DA0: for outcome > 1, v25 = cmd+1252 (the evaluator's humBonus:
    // 20 for the type-win/eliminate outcomes, 10 become-mayor, 1
    // go-straight, never written on a loss) and `if (v25) { if (v25 > 1)
    // v24 += v25; } else if (!type) v24 -= 5;`.
    if (outcome_code <= 1) return 0;   // running / aborted: scored flat
    int v25 = 0;
    if (outcome_code == 3) v25 = 10;
    else if (outcome_code == 4) v25 = 1;
    else if (outcome_code >= 2 && outcome_code <= 7) v25 = 20;
    if (v25 != 0) return v25 > 1 ? v25 : 0;   // Straight's 1 adds 0
    return victory_type == 0 ? -5 : 0;         // a type-0 loss docks 5
}

void hof_fill_scored(HofRecord& nr, const HofLiveMetrics& m, int bonus,
                     std::uint32_t person_id, std::uint32_t career) {
    // 0x667DA0: the four bucket walks read metric + base (v58 + +1236,
    // v59 + +1240, v60 + +1244, +1248 + +1264 + +1268) ...
    const int pts = hof_score_points(m.blocks + m.base_blocks,
                                     m.members + m.base_members,
                                     m.wealth + m.base_wealth, m.crime);
    nr.score = std::clamp(pts + bonus, 0, 100);
    // ... but the record stores the RAW v58 / v59 / v60 (`v55[v34 + 4] =
    // v35 = v58` ... `+ 12 = v60`), `+16 = *(a2 + 1232)`, `+80 = *(a2 + 64)`
    // (the command's id) and `v56[v34 / 4] = *(a2 + 2084)` (= record +96,
    // v56 sitting 96 bytes into the record array).
    const auto i32 = [](std::int64_t v) {
        return static_cast<std::int32_t>(
            std::clamp<std::int64_t>(v, INT32_MIN, INT32_MAX));
    };
    nr.territory = i32(m.blocks);
    nr.manpower = i32(m.members);
    nr.wealth = i32(m.wealth);
    nr.kills = m.kills;
    nr.seed = person_id;
    nr.career = career;
}

int hof_insert(std::vector<HofRecord>& rows, const HofRecord& nr) {
    // 0x667DA0 L147-239: the career key is the +96 id (cmd+2084);
    // while a caller leaves it unset the +80 seed stands in (the recode's
    // pre- records carry the career stamp there). Default rows never
    // match a live key.
    const auto key_of = [](const HofRecord& r) {
        return r.career != 0 ? r.career : r.seed;
    };
    const std::uint32_t me = key_of(nr);
    const auto mine = [&](const HofRecord& r) {
        return me != 0 && !r.is_default && key_of(r) == me;
    };
    // 1. A qualifying slot: a row the new score beats or ties that is NOT
    //    this career's own. None -> no write (the old row stands).
    bool room = false;
    for (const HofRecord& r : rows)
        if (r.score <= nr.score && !mine(r)) {
            room = true;
            break;
        }
    if (!room) return -1;
    // 2. Remove the career's previous row (one per career).
    for (std::size_t i = 0; i < rows.size(); ++i)
        if (mine(rows[i])) {
            rows.erase(rows.begin() + static_cast<std::ptrdiff_t>(i));
            break;
        }
    // 3. Insert above the first row the score beats-or-ties.
    std::size_t slot = 0;
    while (slot < rows.size() && rows[slot].score > nr.score) ++slot;
    if (slot >= kHofRecords) return -1;
    rows.insert(rows.begin() + static_cast<std::ptrdiff_t>(slot), nr);
    if (rows.size() > kHofRecords) rows.resize(kHofRecords);
    return static_cast<int>(slot);
}

}  // namespace goc::game
