// Witness machinery — see witness.h for the retail anchors.
#include "core/police/witness.h"

#include <cstdlib>
#include <cstring>

#include "core/police/justice.h"
#include "core/police/payroll.h"
#include "core/sim/gang.h"

namespace goc::core {

namespace {

std::uint32_t fnv(std::uint32_t h, std::uint32_t v) {
    return (h ^ v) * 16777619u;
}

bool gangster_tag(std::uint8_t t) { return t == 28 || t == 29 || t == 31; }

// The keeper's business test shared by both 0x5A3C90 arms: the home cell is
// a type 3/9 business (vt+0x20 GetType) whose racket owner (vt+0xB0) is set
// and is not src's gang (src+0x74 null, or owner+0xF8 != gang+0xF8).
int owner_against(const Cell& home, const Entity& src) {
    if (home.type != 3 && home.type != 9) return -1;
    if (home.racket_gang < 0 || home.racket_gang > 3) return -1;
    if (src.gang == home.racket_gang) return -1;
    return home.racket_gang;
}

}  // namespace

MarkerWitness& WitnessSystem::keeper(std::size_t cell_index) {
    if (cell_index >= keepers_.size()) keepers_.resize(cell_index + 1);
    return keepers_[cell_index];
}

void WitnessSystem::on_witnessed(Entity& src, int g,
                                 std::vector<GangDef>& gangs) {
    if (g < 0 || g > 3) return;   // 0x462720's switch default
    src.seen_cooldown[static_cast<std::size_t>(g)] = kSeenByte;   // 0x5D24F0
    if (static_cast<std::size_t>(g) >= gangs.size()) return;
    GangDef& gd = gangs[static_cast<std::size_t>(g)];
    ++gd.witness_count;                                     // +0x520
    if (src.territory_gang == g) ++gd.witness_on_turf;      // +0x524
}

void WitnessSystem::on_witness_cleared(const Entity& src, int g,
                                       std::vector<GangDef>& gangs) {
    // 0x462620 (vt+0x94; the CIV16 side is the nullsub 0x5D24E0 — the +0x5C
    // byte is NOT cleared).
    if (g < 0 || g > 3 || static_cast<std::size_t>(g) >= gangs.size()) return;
    GangDef& gd = gangs[static_cast<std::size_t>(g)];
    --gd.witness_count;
    if (src.territory_gang == g) --gd.witness_on_turf;
}

void WitnessSystem::territory_update(Entity& e, const CityGrid& grid,
                                     std::vector<GangDef>& gangs) {
    const std::uint8_t was = e.territory_gang;
    const auto* claims = grid.block_claims(e.fine_col / 5u, e.fine_row / 5u);
    if (claims)
        for (std::size_t g = 0; g < 4; ++g)   // the LAST covering gang wins
            if ((*claims)[g] > 0) e.territory_gang = static_cast<std::uint8_t>(g);
    const std::uint8_t now = e.territory_gang;
    if (was == now) return;
    if (was < 4 && e.seen_cooldown[was] && was < gangs.size())
        --gangs[was].witness_on_turf;
    if (now < 4 && e.seen_cooldown[now] && now < gangs.size())
        ++gangs[now].witness_on_turf;
}

void WitnessSystem::prune(MarkerWitness& m, int col, int row,
                          EntityStore& entities, std::vector<GangDef>& gangs) {
    auto& all = entities.all_mutable();
    std::uint32_t i = 0;
    while (m.count > i) {
        const std::uint32_t s1 = m.slot[i];
        const Entity* e =
            (s1 > 0 && s1 <= all.size()) ? &all[s1 - 1] : nullptr;
        // Dead = the +0x24 life bits (custody/aboard are state 3 / the
        // hidden rider: neither counts as dead here, 0x5A4000 reads only
        // the life mask and the positions).
        const bool keep =
            e && e->alive && std::abs(static_cast<int>(e->fine_row) - row) <= kPruneCells &&
            std::abs(static_cast<int>(e->fine_col) - col) <= kPruneCells;
        if (!keep) {
            if (e)
                on_witness_cleared(*e, (m.gang_bits >> (2 * i)) & 3, gangs);
            // memcpy(slot+i, slot+i+1, 12 - 4i): the last dword stays.
            for (std::uint32_t k = i; k < 3; ++k) m.slot[k] = m.slot[k + 1];
            const std::uint8_t b = m.gang_bits;
            switch (i) {
                case 0: m.gang_bits = static_cast<std::uint8_t>(b >> 2); break;
                case 1:
                    m.gang_bits = static_cast<std::uint8_t>(
                        (b & 3) | ((b & 0xF3) >> 2));
                    break;
                case 2:
                    m.gang_bits = static_cast<std::uint8_t>(
                        (b & 0xF) | ((b & 0xC3) >> 2));
                    break;
                default: m.gang_bits = static_cast<std::uint8_t>(b & 0x3F); break;
            }
            m.count = static_cast<std::uint8_t>((m.count - 1) & 3);
        }
        ++i;   // retail advances past the shifted-in slot too
    }
}

void WitnessSystem::on_gangster_seen(MarkerWitness& m, std::size_t cell_index,
                                     const Cell& home, std::uint32_t src1,
                                     EntityStore& entities,
                                     std::vector<GangDef>& gangs,
                                     std::uint64_t tick, int human_gang,
                                     std::vector<WitnessPost>& posts) {
    auto& all = entities.all_mutable();
    if (src1 == 0 || src1 > all.size()) return;
    Entity& src = all[src1 - 1];
    if (!gangster_tag(src.raw_tag)) return;
    // (rand & 0xFF) > src+0xB0 (stealth) — the pure-hash stand-in.
    std::uint32_t h = 2166136261u;
    h = fnv(h, src.id);
    h = fnv(h, static_cast<std::uint32_t>(cell_index));
    h = fnv(h, static_cast<std::uint32_t>(tick));
    h = fnv(h, static_cast<std::uint32_t>(tick >> 32));
    if ((h & 255u) <= src.stealth) return;
    const auto post = [&](int owner) {
        WitnessPost p;
        p.src_index1 = src1;
        p.owner_gang = owner;
        p.cell_index = cell_index;
        if (owner == human_gang) posts.push_back(p);
        else ++posts_ai_;
    };
    const int owner = owner_against(home, src);
    // Arm 1: src stands ON the keeper's home cell (+0x3E/+0x3F) — the
    // keeper's home is its business master cell.
    if (owner >= 0 && src.fine_col == home.fine_col && src.fine_row == home.fine_row)
        post(owner);
    // Arm 2: a new witness record.
    if (m.is_witness_of(src1) || owner < 0) return;
    m.gang_bits = static_cast<std::uint8_t>(
        m.gang_bits | (owner << (2 * (m.count & 3))));
    m.slot[m.count & 3] = src1;
    m.count = static_cast<std::uint8_t>((m.count + 1) & 3);
    on_witnessed(src, owner, gangs);
    // 1 in 7 (rand % 7, call tag 0x1C5) names src to the owner (0x4615A0).
    if (fnv(h ^ 0x9E3779B9u, 0x1C5u) % 7u == 0u)
        src.identity_known_mask = static_cast<std::uint8_t>(
            src.identity_known_mask | (1u << static_cast<unsigned>(owner)));
    post(owner);
}

void WitnessSystem::tick(EntityStore& entities, const CityGrid& grid,
                         std::vector<GangDef>& gangs, int human_gang,
                         std::vector<WitnessPost>& posts) {
    const std::uint64_t tick = ++serial_;
    auto& all = entities.all_mutable();
    // S25: a man the latch has not seen yet is seeded with his cell, not "none". Retail's
    // broadcast fires only when the gangster's own move step changes his cell inside one
    // Update (0x6F22D0 @0x6F2559..0x6F2597: +0x4 / +0x6 saved, 0x405795 steps, vt+0x88
    // only on a difference), so a man standing still never broadcasts - not at the load,
    // not when he first appears in the store. The "none" seed made every gangster on the
    // map broadcast on the first heavy tick, section 5's free men standing on their
    // business cells among them (c5939650; telegram_seen_rival_gate_is_a_byte_ai9).
    // CHOICE (the tick-latch reduction): a man's move on the very tick he joins the store
    // is not broadcast.
    while (prev_cell_.size() < all.size()) {
        const Entity& e = all[prev_cell_.size()];
        prev_cell_.push_back((static_cast<std::uint32_t>(e.fine_row) << 16) | e.fine_col);
    }
    const auto master_index = [&](std::uint32_t c, std::uint32_t r) -> long long {
        const Cell* cell = grid.at(c, r);
        if (!cell) return -1;
        if (cell->master_col != 0xFFFF) {
            const Cell* mm = grid.at(cell->master_col, cell->master_row);
            if (mm) cell = mm;
        }
        // The building-cell gate of 0x5DD420 (GetType 1..11, mask bit 0)
        // and the vt+0xA8 occupier: the keeper exists only on an occupied
        // master.
        if (cell->type < 1 || cell->type > 11 || !cell->occupied) return -1;
        return static_cast<long long>(cell - grid.cells().data());
    };
    // 1. The gangsters' Update tails: cell-change broadcast + 0x462820.
    for (std::size_t i = 0; i < all.size(); ++i) {
        Entity& e = all[i];
        if (e.kind != EntityKind::Person || !gangster_tag(e.raw_tag)) continue;
        if (!e.on_map()) continue;
        if ((static_cast<std::uint64_t>(i) + tick) % 64 == 0)
            territory_update(e, grid, gangs);
        const std::uint32_t key =
            (static_cast<std::uint32_t>(e.fine_row) << 16) | e.fine_col;
        if (prev_cell_[i] == key) continue;
        prev_cell_[i] = key;
        // vt+0x88(radius 1, code 9, mask 1, now 0): setPending on every
        // keeper around him (the last writer wins the one slot).
        for (int dy = -1; dy <= 1; ++dy)
            for (int dx = -1; dx <= 1; ++dx) {
                const int c = static_cast<int>(e.fine_col) + dx;
                const int r = static_cast<int>(e.fine_row) + dy;
                if (c < 0 || r < 0) continue;
                const long long mi = master_index(static_cast<std::uint32_t>(c),
                                                  static_cast<std::uint32_t>(r));
                if (mi < 0) continue;
                set_pending(keeper(static_cast<std::size_t>(mi)),
                            static_cast<std::uint32_t>(i + 1), 9);
            }
    }
    // 2. Every keeper's 0x5A40A0 Update.
    const auto& cells = grid.cells();
    for (std::size_t ci = 0; ci < keepers_.size() && ci < cells.size(); ++ci) {
        MarkerWitness& m = keepers_[ci];
        const Cell& home = cells[ci];
        if (!home.occupied) continue;   // no keeper on this cell
        // ++tick; every 64th — the phase (init2's rand & 0xFF stand-in) is
        // (cell index * 37), so the byte is a pure function of the serial.
        m.tick = static_cast<std::uint8_t>(ci * 37u + tick);
        if ((m.tick & 0x3F) != 0) continue;
        prune(m, home.fine_col, home.fine_row, entities, gangs);
        if (m.pending1) {   // 0x5A3C70
            const std::uint32_t s1 = m.pending1;
            const std::uint8_t code = m.pending_code;
            if (code == 9)
                on_gangster_seen(m, ci, home, s1, entities, gangs, tick,
                                 human_gang, posts);
            // Code 22 (squad violence: the 0x480A90 / 0x480C60 message
            // pair) has no producer in the recode yet.
            m.pending1 = 0;
            m.pending_code = 0;
        }
    }
}

void WitnessSystem::weekly_reset() {
    for (MarkerWitness& m : keepers_) {
        m.gang_bits = 0;
        m.pending1 = 0;
        m.count = 0;
    }
}

int value_score_person(const Entity& person, std::uint32_t person_index1,
                       int gang, const JusticeSystem* justice,
                       const data::GameConstants* k) {
    const int res = person_resistance(person, gang);
    // The two class overrides (vt+0x64 row): police17 0x51B290
    // = POLICE base + mult * res / 255; walker25 0x702F30 = the REPORTER
    // pair 902AA0/9027AC (2000/2000 stock, its file index is
    // not enumerated in GameConstants, so the stock values stand).
    if (person.raw_tag == 17)
        return data::constant_or(k, data::GameConstants::kPoliceBribeBase, 500) +
               data::constant_or(k, data::GameConstants::kPoliceBribeMult, 500) *
                   res / 255;
    if (person.raw_tag == 25) return 2000 + 2000 * res / 255;
    if (justice && gang >= 0 && gang <= 3) {
        const CrimeEvent* hit = nullptr;
        for (std::uint8_t owner = 0; owner < 2 && !hit; ++owner)
            for (const CrimeEvent& c : justice->crimes()) {
                if (c.owner != owner) continue;
                for (std::uint32_t w : c.witnesses)
                    if (w == person_index1) { hit = &c; break; }
                if (hit) break;
            }
        if (hit)
            return data::constant_or(k, data::GameConstants::kPeopleCaseBribeBase, 1000) +
                   data::constant_or(k, data::GameConstants::kPeopleCaseBribeMult, 1000) *
                       (hit->suspicion + res) / 510;
    }
    return data::constant_or(k, data::GameConstants::kPeopleBribeBase, 300) +
           data::constant_or(k, data::GameConstants::kPeopleBribeMult, 300) * res / 255;
}

int value_score_keeper(const Cell& keeper_cell, int gang,
                       const data::GameConstants* k) {
    // a2 >= 4 reads 0 for both bytes (0x5A45B0's `a2 < 3 || a2 == 3`).
    int v = 0;
    if (gang >= 0 && gang <= 3)
        v = static_cast<int>(keeper_cell.occ_hostility[gang]) -
            keeper_cell.occ_fear[gang];
    const int res = static_cast<std::uint8_t>((v + 256) >> 1);
    return data::constant_or(k, data::GameConstants::kOwnerBribeBase, 200) +
           data::constant_or(k, data::GameConstants::kOwnerBribeMult, 300) * res / 255;
}

}  // namespace goc::core
