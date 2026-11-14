// W19-2 generation/combat table parsers — see gen_tables.h for the retail
// anchors. Token-stream readers over the XTX-decoded text (comments to EOL
// stripped), matching the sequential retail loaders.
#include "data/xtx/gen_tables.h"

#include <cctype>
#include <fstream>
#include <iterator>

#include "data/xtx/xtx.h"

namespace goc::data {

namespace {

// Strip '#' comments, then split the remainder into signed int tokens.
// Refuses (nullopt semantics via the `ok` flag) on any non-numeric token —
// the retail readers only ever see ints outside comments.
struct IntStream {
    std::vector<long> toks;
    std::size_t pos = 0;
    bool ok = true;

    explicit IntStream(const std::string& text) {
        std::string clean;
        clean.reserve(text.size());
        bool comment = false;
        for (char ch : text) {
            if (ch == '#') comment = true;
            if (ch == '\n' || ch == '\r') comment = false;
            clean.push_back(comment ? ' ' : ch);
        }
        std::size_t i = 0;
        while (i < clean.size()) {
            const unsigned char c = static_cast<unsigned char>(clean[i]);
            if (std::isspace(c)) { ++i; continue; }
            const bool neg = clean[i] == '-';
            std::size_t j = i + (neg ? 1 : 0);
            if (j >= clean.size() ||
                !std::isdigit(static_cast<unsigned char>(clean[j]))) {
                ok = false;
                return;
            }
            long v = 0;
            while (j < clean.size() &&
                   std::isdigit(static_cast<unsigned char>(clean[j]))) {
                v = v * 10 + (clean[j] - '0');
                ++j;
            }
            toks.push_back(neg ? -v : v);
            i = j;
        }
    }
    long next() {
        if (pos >= toks.size()) { ok = false; return 0; }
        return toks[pos++];
    }
    bool done() const { return pos == toks.size(); }
};

std::optional<std::string> read_decoded(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return std::nullopt;
    std::vector<std::uint8_t> raw{std::istreambuf_iterator<char>(f),
                                  std::istreambuf_iterator<char>()};
    const std::vector<std::uint8_t> dec = xtx_decode(raw);
    return std::string(dec.begin(), dec.end());
}

}  // namespace

// ---- Cart.xtx ---------------------------------------------------------------
std::optional<CartTable> CartTable::parse(const std::string& text) {
    IntStream in(text);
    if (!in.ok) return std::nullopt;
    CartTable out;
    const long n = in.next();
    if (!in.ok || n <= 0 || n > 64) return std::nullopt;
    out.types_.resize(static_cast<std::size_t>(n));
    for (long t = 0; t < n && in.ok; ++t) {
        (void)in.next();   // attack-type id: read, DISCARDED (0x464A80)
        for (int s = 0; s < 4 && in.ok; ++s) {
            const long rows = in.next();
            if (!in.ok || rows < 0 || rows > 32) return std::nullopt;
            auto& sec = out.types_[static_cast<std::size_t>(t)]
                            .sections[static_cast<std::size_t>(s)];
            sec.reserve(static_cast<std::size_t>(rows));
            for (long r = 0; r < rows && in.ok; ++r) {
                CartRow row;
                row.result = static_cast<std::uint8_t>(in.next());
                row.trigger_frame = static_cast<std::uint8_t>(in.next());
                (void)in.next();   // waitTime: read, DISCARDED (stock 0)
                row.miss_turns = static_cast<std::uint8_t>(in.next());
                row.damage = static_cast<std::uint8_t>(in.next());
                sec.push_back(row);
            }
        }
    }
    if (!in.ok || !in.done()) return std::nullopt;
    return out;
}

std::optional<CartTable> CartTable::load(const std::string& path) {
    auto text = read_decoded(path);
    if (!text) return std::nullopt;
    return parse(*text);
}

const CartRow* CartTable::pick(std::size_t attack_type, bool hit, bool behind,
                               std::uint32_t rand_val) const {
    if (attack_type >= types_.size()) return nullptr;
    // File section order: nonHitBehind, hitBehind, nonHitFront, hitFront.
    const std::size_t sec = (behind ? 0u : 2u) + (hit ? 1u : 0u);
    const auto& rows = types_[attack_type].sections[sec];
    if (rows.empty()) return nullptr;
    return &rows[rand_val % rows.size()];
}

const std::vector<std::uint8_t>& CartTable::weapon_types(int weapon_in_hand) {
    static const std::vector<std::uint8_t> kFists{1, 2, 5};
    static const std::vector<std::uint8_t> kClub{0, 3, 6};
    static const std::vector<std::uint8_t> kKnife{4, 7};
    if (weapon_in_hand == 4 || weapon_in_hand == 5) return kClub;
    if (weapon_in_hand == 11) return kKnife;
    return kFists;
}

// ---- Character Generation.xtx ------------------------------------------------
std::optional<CharGenTable> CharGenTable::parse(const std::string& text) {
    IntStream in(text);
    if (!in.ok) return std::nullopt;
    CharGenTable out;
    const long n = in.next();
    if (!in.ok || n <= 0 || n > 64) return std::nullopt;
    out.recs_.reserve(static_cast<std::size_t>(n));
    for (long i = 0; i < n && in.ok; ++i) {
        CharGenRecord r;
        r.weight = static_cast<int>(in.next());
        r.int_min = static_cast<int>(in.next());
        r.int_range = static_cast<int>(in.next());
        for (int s = 0; s < 10; ++s) {
            r.skill_min[static_cast<std::size_t>(s)] =
                static_cast<int>(in.next());
            r.skill_range[static_cast<std::size_t>(s)] =
                static_cast<int>(in.next());
        }
        out.total_weight_ += r.weight;
        out.recs_.push_back(r);
    }
    if (!in.ok || !in.done() || out.total_weight_ <= 0) return std::nullopt;
    return out;
}

std::optional<CharGenTable> CharGenTable::load(const std::string& path) {
    auto text = read_decoded(path);
    if (!text) return std::nullopt;
    return parse(*text);
}

std::size_t CharGenTable::pick_archetype(std::uint32_t rand_val) const {
    long v = static_cast<long>(rand_val % static_cast<std::uint32_t>(
                                              total_weight_));
    std::size_t idx = 0;
    while (idx + 1 < recs_.size() && v >= recs_[idx].weight) {
        v -= recs_[idx].weight;
        ++idx;
    }
    return idx;
}

// ---- Hoods.xtx ----------------------------------------------------------------
std::optional<HoodsTable> HoodsTable::parse(const std::string& text) {
    IntStream in(text);
    if (!in.ok) return std::nullopt;
    HoodsTable out;
    const long n = in.next();
    if (!in.ok || n <= 0 || n > 128) return std::nullopt;
    out.recs_.reserve(static_cast<std::size_t>(n));
    for (long i = 0; i < n && in.ok; ++i) {
        HoodRecord r;
        r.gender = static_cast<std::uint8_t>(in.next());
        r.intelligence = static_cast<std::uint8_t>(in.next());
        for (int s = 0; s < 10; ++s)
            r.skills[static_cast<std::size_t>(s)] =
                static_cast<std::uint8_t>(in.next());
        r.ethnic = static_cast<std::uint8_t>(in.next());
        r.first_idx = static_cast<std::uint8_t>(in.next());
        r.second_idx = static_cast<std::uint8_t>(in.next());
        r.nick_idx = static_cast<std::uint8_t>(in.next());
        r.head = static_cast<std::uint8_t>(in.next());
        r.hair = static_cast<std::uint8_t>(in.next());
        r.eyes = static_cast<std::uint8_t>(in.next());
        r.nose = static_cast<std::uint8_t>(in.next());
        r.mouth = static_cast<std::uint8_t>(in.next());
        out.recs_.push_back(r);
    }
    if (!in.ok || !in.done()) return std::nullopt;
    return out;
}

std::optional<HoodsTable> HoodsTable::load(const std::string& path) {
    auto text = read_decoded(path);
    if (!text) return std::nullopt;
    return parse(*text);
}

}  // namespace goc::data
