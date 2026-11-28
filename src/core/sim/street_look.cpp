// The gang-member street look. Retail anchors, all read for this port:
//   0x6F66E0  StreetLook(cand)       — the per-candidate body (thunk 0x405A88)
//   0x6F69A0  CellVisit(x, y)        — road cells only; the chain occupants of
//                                      kind >= 0x10 and tag-12/13 passengers
//   0x6F6B10  RingScan               — own cell + square rings radius 1..9
//   0x6F6BE0  LookAhead(dx, dy)      — the walk-direction ray family
//   0x6F6E20  LookNow                — goal switch: 2 → LookAhead, 1/3/6/7 or
//                                      no goal → RingScan, else nothing
//   0x5A3F10  vt+0x48 prune          — drop dead / invalid threat slots
//   0x6F6AC0  vt+0x40 isWitnessOf    — gang classes (28/29/31)
//   0x6F6660 / 0x5A4000 vt+0x44      — the slot validity tests
//   0x5DE530 / 0x4E0A20 vt+0xB4      — "the gang I am attacking" (goal 3)
//   0x6F76B0  AcquireTarget(0)       — prune + look + filter + nearest
//   0x6F22D0  hood tick              — the goal-1 / goal-2 / goal-6 cadences
//   0x6F84B0 → 0x4C9A60 case 21      — "one of my men died" (the boss looks)
// Reductions (each named at its site): the goal is read off the recode's
// order/movement state; the RNG rolls are pure hashes (the v0.13.44
// no-draw doctrine the seen-rival scan follows); the witness counters
// gang+0x520/+0x524 (vt+0x94/+0x98's 0x462620/0x462720 tails) have no
// recode reader and are not kept; the event book type-2 record (0x4386E0)
// is not booked. Ports the event-0/21 consumers (0x4CA5E0
// consider-attack, 0x4CA710 the interaction dispatch, the 0x4C8520 engage
// builder, the 0x4CB790 flee) — see the block below.
#include "core/sim/world.h"

#include <cstdlib>

#include "core/combat/combat.h"
#include "core/entity/person_class.h"   // CLASS30-READERS
#include "core/sim/sim_log.h"

namespace goc::core {

namespace {

// The +0x44 random phase (Mobile_init2 RNG call tag 0x1B9) as a pure
// per-id byte — retail rolls it once at init and saves the byte; the recode
// keeps look_tick as the counter and adds this phase at every read.
std::uint8_t street_look_phase(std::uint32_t id) {
    return static_cast<std::uint8_t>((id * 2654435761u) >> 24);
}

std::uint8_t look_t(const Entity& e) {
    return static_cast<std::uint8_t>(e.look_tick + street_look_phase(e.id));
}

// CLASS30-READERS: the class byte of entity i (person_class): the gang's command
// object reads 30 (the recode's raw_tag-31 boss), a raw-28 lieutenant record 31.
int cls_at(const std::vector<Entity>& all, std::size_t i, const GangCommands& commands) {
    return person_class(all[i], static_cast<std::uint32_t>(i) + 1, &commands);
}

// Classes 28 / 29 / 31 (the command, 30, is not one).
bool gang_class(const std::vector<Entity>& all, std::size_t i, const GangCommands& commands) {
    return field_class(cls_at(all, i, commands));
}

bool is_person_class(const Entity& e) {   // entity_is_person 0x712D30
    return e.kind == EntityKind::Person && e.raw_tag >= 26 && e.raw_tag <= 31;
}

int gang_code(const Entity& e) {   // +0x84 & 0x1F (15 = none)
    return e.gang >= 0 && e.gang <= 3 ? e.gang : 15;
}

}  // namespace

std::uint32_t World::street_look_hash(std::uint32_t a, std::uint32_t b,
                                      std::uint32_t salt) const {
    std::uint32_t h = 2166136261u;
    const auto fnv = [&h](std::uint32_t v) { h = (h ^ v) * 16777619u; };
    fnv(a);
    fnv(b);
    fnv(salt);
    fnv(week_);
    fnv(static_cast<std::uint32_t>(scheduler_.tick_count() - week_tick_base_));
    return h;
}

// vt+0xB4: 0x5DE530 (persons) — in a Shoot goal (type 3) with a target:
// the target's gang when it is a person (26..31), 15 otherwise; no such
// goal → -1. 0x4E0A20 (owners / lieutenants / the boss): their own answer,
// else the first staff member (+0x114 list) whose answer is not -1.
// Reduction: goal 3 = a current Shoot order, or a KillPerson order whose
// approach walk has ended (the recode exec shoots from where it stops).
int World::street_look_attack_gang(std::size_t index,
                                   std::uint32_t* target1) const {
    const auto& all = entities_.all();
    const auto own = [&](std::size_t k, std::uint32_t* t1) -> int {
        const OrderQueue* q = orders_.queue(k);
        const Order* o = q ? q->current() : nullptr;
        if (!o || o->target_index1 == 0 || o->target_index1 > all.size())
            return -1;
        if (o->kind != OrderKind::Shoot &&
            !(o->kind == OrderKind::KillPerson && !movement_.goto_active(k)))
            return -1;
        if (t1) *t1 = o->target_index1;
        const Entity& t = all[o->target_index1 - 1];
        return is_person_class(t) ? gang_code(t) : 15;
    };
    const int r = own(index, target1);
    if (r != -1) return r;
    // CLASS30-READERS: the command's vt+0xB4 is 0x5DE530, the person's own answer
    // alone (vtable off_781428); 28 / 31's 0x4E0A20 adds the staff fallback.
    const int cls = cls_at(all, index, gang_boss_index1_);
    if (cls != 28 && cls != 31) return -1;
    const std::uint32_t me1 = static_cast<std::uint32_t>(index) + 1;
    for (std::size_t k = 0; k < all.size(); ++k) {
        if (all[k].kind != EntityKind::Person || all[k].head_index1 != me1)
            continue;
        const int s = own(k, nullptr);
        if (s != -1) return s;
    }
    return -1;
}

// vt+0x44: hoods 0x6F6660 — alive, |dx| < 10, |dy| < 10 and a clear line;
// tags 28/31 0x4DCC10 — on the returning-home leg (+0x150 bit 0, the
// recode's ReturnToBase order) 0x5A4000 (alive, both deltas <= 3), else
// 0x6F6660.
bool World::street_look_valid(const Entity& looker, const Entity& x) const {
    if (!x.alive) return false;
    const int dx = std::abs(static_cast<int>(x.fine_col) - looker.fine_col);
    const int dy = std::abs(static_cast<int>(x.fine_row) - looker.fine_row);
    // CLASS30-READERS: the command's vt+0x44 is 0x5A4000 itself (both deltas <= 3,
    // no line test), not 28 / 31's 0x4DCC10.
    if (is_gang_command(looker, index1_in(looker, entities_.all()), &gang_boss_index1_))
        return dx <= 3 && dy <= 3;
    if (looker.raw_tag == 28 || looker.raw_tag == 31) {
        const auto& all = entities_.all();
        const std::size_t li = static_cast<std::size_t>(&looker - all.data());
        const OrderQueue* q = li < all.size() ? orders_.queue(li) : nullptr;
        const Order* o = q ? q->current() : nullptr;
        if (o && o->kind == OrderKind::ReturnToBase) return dx <= 3 && dy <= 3;
    }
    if (dx >= 10 || dy >= 10) return false;
    return !grid_ || los_clear(*grid_, looker.fine_col, looker.fine_row,
                               looker.sub_x, looker.sub_y, x.fine_col,
                               x.fine_row, x.sub_x, x.sub_y);
}

// 0x5A3F10 vt+0x48: walk the slots; a null / dead / vt+0x44-failing slot is
// dropped (its vt+0x94 witness decrement is the unkept gang counter),
// the following dwords shift down by one (memcpy, the last slot keeps its
// stale copy) and the count drops — and the walk ADVANCES past the
// shifted-in slot (++v4 / ++v3 after the compaction), kept as read.
void World::street_look_prune(std::size_t li) {
    auto& all = entities_.all_mutable();
    Entity& l = all[li];
    unsigned v3 = 0;
    while ((l.threat_count & 3u) > v3) {
        const std::uint32_t s1 = l.threat[v3];
        const bool drop = s1 == 0 || s1 > all.size() ||
                          !street_look_valid(l, all[s1 - 1]);
        if (drop) {
            for (unsigned k = v3; k < 3; ++k) l.threat[k] = l.threat[k + 1];
            l.threat_count = static_cast<std::uint8_t>((l.threat_count - 1) & 3u);
        }
        ++v3;
    }
}

// The 0x6F66E0 slot store (LABEL_32): slot[count] = cand; count = (count +
// 1) & 3 (bits 5-6 wrap — no bound check); cand.vt+0x98(looker gang): the
// civ16 cooldown +0x5C[g] = 0xA6 (0x5D24F0, reached through 0x462720 on
// the gang classes, whose counter tail is not kept).
void World::street_look_slot(std::size_t li, std::size_t ci) {
    auto& all = entities_.all_mutable();
    Entity& l = all[li];
    l.threat[l.threat_count & 3u] = static_cast<std::uint32_t>(ci) + 1;
    l.threat_count = static_cast<std::uint8_t>((l.threat_count + 1) & 3u);
    const int g = gang_code(l);
    if (g <= 3) all[ci].seen_cooldown[static_cast<std::size_t>(g)] = 0xA6;
}

// 0x6F66E0 (06F/006F66E0.txt, whole body; disasm 0x6F66E0-0x6F6997).
void World::street_look_candidate(std::size_t li, std::size_t ci) {
    auto& all = entities_.all_mutable();
    const Entity& l = all[li];
    const Entity& c = all[ci];
    const int lg = gang_code(l);
    if (lg == 15 || !c.alive) return;
    // vt+0x40 isWitnessOf 0x6F6AC0: a cand whose cooldown for my gang still
    // runs is NOT a witness (re-processed); otherwise a slot hit is.
    if (c.seen_cooldown[static_cast<std::size_t>(lg)] == 0)
        for (unsigned k = 0; k < (l.threat_count & 3u); ++k)
            if (l.threat[k] == ci + 1) return;
    if (grid_ && !los_clear(*grid_, l.fine_col, l.fine_row, l.sub_x, l.sub_y,
                            c.fine_col, c.fine_row, c.sub_x, c.sub_y))
        return;   // 0x609200(cand+4, 0) from the looker's position
    std::uint32_t tgt1 = 0;
    const int cg = street_look_attack_gang(ci, &tgt1);
    // A fight not aimed at my gang: Msg_Fight 0x480700 from the looker at
    // the candidate (the 0x6F6743 goal-3 target read — persons only, the
    // tag-28/31 staff fallback carries no target).
    if (cg != 15 && cg != -1 && cg != lg && tgt1 != 0) {
        TelegramRawEvent ev;
        ev.kind = TelegramKind::Fight;
        ev.reporter_index1 = static_cast<std::uint32_t>(li) + 1;
        ev.cell_c = c.fine_col;
        ev.cell_r = c.fine_row;
        telegram_feed_.push_raw(ev);
        ++street_look_stats_.fights;
    }
    if (cg == lg) {   // attacking my gang: always a threat
        street_look_slot(li, ci);
        return;
    }
    // The psycho-mode flag game+0x23EC (the debug page's PSYCHO MODE) slots
    // everyone; it is never set in play and the recode has no such mode.
    // CLASS30-READERS: 0x6F66E0 compares 1Ch / 1Dh / 1Fh (@0x6F67D9-@0x6F67E3): the
    // command (class 30) is never spotted as a rival.
    if (!gang_class(all, ci, gang_boss_index1_)) return;
    const int cgang = gang_code(c);
    if (cgang == 15 || cgang == lg) return;
    // Person_IsIdentityKnownToGang 0x461600 on the CANDIDATE (+0x84 bits
    // 8-11): the look only ever spots rivals the gang already knows by
    // face — it reads identity knownness, it does not write it (review
    // the "writer of person knownness" corrected).
    if (!(c.identity_known_mask & (1u << static_cast<unsigned>(lg)))) return;
    // intelligence(+0x80) + rand % 63 (0x712500, call tag 0x186) > the
    // candidate's stealth (+0xB0). Pure-hash roll (no RNG draw).
    const std::uint32_t h =
        street_look_hash(l.id, c.id, 0x186u + entities_.seed_index(li));
    const int roll = static_cast<int>(l.intelligence) + static_cast<int>(h % 63u);
    if (roll <= static_cast<int>(c.stealth)) return;
    if (c.seen_cooldown[static_cast<std::size_t>(lg)] == 0) {
        // Msg_SeenSomeone 0x481000 into the looker's gang inbox (the recode
        // models the human one: the builder's inbox gate drops the rest).
        TelegramRawEvent ev;
        ev.kind = TelegramKind::SeenRival;
        ev.reporter_index1 = static_cast<std::uint32_t>(li) + 1;
        ev.seen_gang = static_cast<std::int8_t>(cgang);
        ev.cell_c = c.fine_col;
        ev.cell_r = c.fine_row;
        telegram_feed_.push_raw(ev);
        ++street_look_stats_.tips;
        // OrdersBook_AddType2or21 0x4386E0(looker, cand, 0): for the human
        // gang a type-2 event-book node {looker id, cand cell, cand id}
        // (AI gangs: nothing — the a4 = 0 path frees the block and returns).
        // The Other Gangs report reads it.
        if (lg < static_cast<int>(gangs_.size()) && gangs_[static_cast<std::size_t>(lg)].human)
            orders_.book_seen_rival(static_cast<std::uint32_t>(li) + 1,
                                    static_cast<std::uint32_t>(ci) + 1, c.fine_col, c.fine_row);
        // The bark: employer == the human gang (game+0x210 == looker+0x74)
        // → 0x401F32(pos, rand % 2 + 2, gender +0x28 bit 0) Enemyspotted.
        if (lg < static_cast<int>(gangs_.size()) &&
            gangs_[static_cast<std::size_t>(lg)].human &&
            street_look_barks_.size() < 64) {
            const std::uint32_t hb = (h ^ 0x9E3779B9u) * 16777619u;
            street_look_barks_.push_back(
                {static_cast<std::uint32_t>(li),
                 static_cast<std::uint8_t>(2u + ((hb >> 8) & 1u))});
        }
        sim_log("look: g%d tag-%u id %u spotted g%d id %u at %u,%u", lg,
                l.raw_tag, l.id, cgang, c.id, c.fine_col, c.fine_row);
    }
    street_look_slot(li, ci);
}

// 0x6F69A0 CellVisit: a road cell (GetType 0) only; every chain occupant
// of kind >= 0x10, and the passengers of the tag-12/13 cars standing there
// (the recode's riders, bound by vehicle_index1). Chain order = the
// recode's entity order on the cell (reduction).
void World::street_look_visit(std::size_t li, int col, int row) {
    if (!grid_ || col < 0 || row < 0) return;
    const Cell* c = grid_->at(static_cast<std::uint32_t>(col),
                              static_cast<std::uint32_t>(row));
    if (!c || c->type != 0) return;
    const std::size_t w = grid_->width() * 5u;
    const std::size_t key = static_cast<std::size_t>(row) * w +
                            static_cast<std::size_t>(col);
    if (key >= look_cell_head_.size()) return;
    for (std::uint32_t k1 = look_cell_head_[key]; k1 != 0;
         k1 = look_cell_next_[k1 - 1])
        street_look_candidate(li, k1 - 1);
    ++street_look_stats_.looks;
}

// The per-heavy-tick occupant index: persons standing on the map (alive or
// not — the look tests alive itself) plus riders at their car's cell.
void World::street_look_index() {
    if (!grid_) return;
    const auto& all = entities_.all();
    const std::size_t w = grid_->width() * 5u;
    const std::size_t h = grid_->height() * 5u;
    look_cell_head_.assign(w * h, 0);
    look_cell_next_.assign(all.size(), 0);
    for (std::size_t i = all.size(); i-- > 0;) {   // head-insert: index order
        const Entity& e = all[i];
        if (e.kind != EntityKind::Person || e.raw_tag < 0x10) continue;
        if (e.custody) continue;
        std::uint16_t col = e.fine_col, row = e.fine_row;
        if (e.aboard) {
            if (e.vehicle_index1 == 0 || e.vehicle_index1 > all.size()) continue;
            const Entity& v = all[e.vehicle_index1 - 1];
            col = v.fine_col;
            row = v.fine_row;
        }
        if (col >= w || row >= h) continue;
        const std::size_t key = static_cast<std::size_t>(row) * w + col;
        look_cell_next_[i] = look_cell_head_[key];
        look_cell_head_[key] = static_cast<std::uint32_t>(i) + 1;
    }
}

// 0x6F6E20 LookNow after the vt+0x48 prune; `ring` picks 0x6F6B10, else
// 0x6F6BE0(dx, dy). The coordinate words are i16 like retail's.
void World::street_look_scan(std::size_t li, bool ring, int dx, int dy) {
    street_look_prune(li);
    const Entity& l = entities_.all()[li];
    const int x = l.fine_col, y = l.fine_row;
    const auto v = [&](int cx, int cy) {
        street_look_visit(li, static_cast<std::int16_t>(cx),
                          static_cast<std::int16_t>(cy));
    };
    if (ring) {   // 0x6F6B10
        v(x, y);
        for (int r = 1; r < 10; ++r) {
            for (int i = -r; i <= r; ++i) {
                v(x - r, y + i);
                v(x + r, y + i);
            }
            for (int j = 1 - r; j < r; ++j) {
                v(x + j, y - r);
                v(x + j, y + r);
            }
        }
        return;
    }
    // 0x6F6BE0 (06F/006F6BE0.txt L37-148).
    if (dx != 0 && dy != 0) {
        int v3 = x, v4 = y, v25 = x, v27 = y, v21 = x, v23 = y;
        for (int k = 0; k < 4; ++k) {
            v(v3, v4);
            v3 += dx;
            v4 += dy;
        }
        for (int s = 1; s < 7; ++s) {
            if (s & 1) {
                v27 += dy;
                v21 += dx;
            } else {
                v25 -= dx;
                v23 -= dy;
            }
            int v5 = v23, v6 = v25, v29 = v21, v19 = v27;
            for (int k = 0; k < 4; ++k) {
                v(v6, v19);
                v(v29, v5);
                v29 += dx;
                v5 += dy;
                v6 += dx;
                v19 += dy;
            }
        }
        return;
    }
    int v9 = x, v10 = y, v26 = x, v28 = y, v22 = x, v24 = y;
    for (int k = 0; k < 5; ++k) {
        v(v9, v10);
        v9 += dx;
        v10 += dy;
    }
    for (int s = 0; s < 4; ++s) {
        int v11 = v24 - dx;
        int v12 = v22 - dy;
        v26 += dy;
        int v20 = v26;
        v28 += dx;
        int v18 = v28;
        v22 -= dy;
        v24 -= dx;
        for (int k = 0; k < 4; ++k) {
            v(v20, v18);
            v(v12, v11);
            v12 += dx;
            v11 += dy;
            v20 += dx;
            v18 += dy;
        }
    }
}

// 0x6F76B0 phase C keep test (L335-384). Kept: a slot attacking the
// looker's gang (vt+0xB4 == looker gang); a gang PERSON (26..31, gang !=
// 15) scored `0x5A4400(h) - (loyalty >> 3) + 16` on the looker's own
// attitude pair, against the employer's stance toward h (+0x4BB[h]):
// cease-fire → > 50 on the employer's turf (0x411D30 on +0x54C), else >
// 200; aggression → > 50; war → always; alliance / peace → dropped.
bool World::threat_kept(const Entity& looker, const Entity& s) const {
    const auto& all = entities_.all();
    const std::size_t si = static_cast<std::size_t>(&s - all.data());
    if (si < all.size() && street_look_attack_gang(si, nullptr) == gang_code(looker))
        return true;
    if (!is_person_class(s)) return false;
    const int h = gang_code(s);
    if (h == 15) return false;
    const int lg = gang_code(looker);
    if (lg > 3 || static_cast<std::size_t>(lg) >= gangs_.size()) return false;
    const int res =
        static_cast<std::uint8_t>(
            (static_cast<int>(looker.attitude_hostility[static_cast<std::size_t>(h)]) -
             static_cast<int>(looker.attitude_fear[static_cast<std::size_t>(h)]) +
             256) >> 1);
    const int score = res - (looker.loyalty >> 3) + 16;
    const std::uint8_t war =
        gangs_[static_cast<std::size_t>(lg)].stance[static_cast<std::size_t>(h)];
    if (war == kStanceCeaseFire) {
        bool turf = false;
        if (grid_)
            if (const auto* bc = grid_->block_claims(s.fine_col / 5u, s.fine_row / 5u))
                turf = (*bc)[static_cast<std::size_t>(lg)] > 0;
        return turf ? score > 50 : score > 200;
    }
    if (war == kStanceAggression) return score > 50;
    return war == kStanceWar;
}

// 0x6F76B0 with a2 = 0 (the seeded group re-validate of phase A belongs to
// the Attack goal, whose recode Shoot exec keeps its own retargeting — not
// ported). Phase B: vt+0x48 + the LookNow shape; C: the keep filter; D: the
// nearest kept slot by |dx| + |dy| under 10, alive.
std::uint32_t World::acquire_target(std::size_t li) {
    street_look_index();
    return street_look_acquire(li);
}

std::uint32_t World::street_look_acquire(std::size_t li) {
    auto& all = entities_.all_mutable();
    if (li >= all.size()) return 0;
    int dx = 0, dy = 0;
    const bool walking = movement_.walk_dir(li, dx, dy);
    const OrderQueue* q = orders_.queue(li);
    const Order* o = q ? q->current() : nullptr;
    const bool attack = o && (o->kind == OrderKind::Shoot ||
                              o->kind == OrderKind::KillPerson ||
                              o->kind == OrderKind::TailPerson);
    // LookNow's switch: goal 2 → look-ahead; 1/3/6/7 → ring.
    street_look_scan(li, attack || !walking || (dx == 0 && dy == 0), dx, dy);
    const Entity& l = all[li];
    std::uint32_t best = 0;
    int best_d = 10;
    for (unsigned k = 0; k < (l.threat_count & 3u); ++k) {
        const std::uint32_t s1 = l.threat[k];
        if (s1 == 0 || s1 > all.size()) continue;
        const Entity& s = all[s1 - 1];
        if (!threat_kept(l, s)) continue;
        const int d = std::abs(static_cast<int>(s.fine_col) - l.fine_col) +
                      std::abs(static_cast<int>(s.fine_row) - l.fine_row);
        if (d < best_d && s.alive) {
            best = s1;
            best_d = d;
        }
    }
    return best;
}

// 0x4C5D70 @0x4C5EA9. A tag 28 / 31 whose order of these kinds ends tells every
// cell within 5 (vt+0x88(5, 3, 20, 1), 0x5DD630). 0x4C9A60 case 20: a person of another gang
// who beats his Stealth, +0x80 + rand % 64 > +0xB0, books the sighting with the order copy
// (0x4386E0's a4). Only the human gang's book keeps a node (L73), and the case's AI half
// 0x407BC1 is the unported 0x4CA710. The roll is pure-hash (no RNG draw), like the
// street look's.
void World::street_look_order_ended(const EndedOrder& eo) {
    switch (static_cast<int>(eo.kind)) {
        case 1: case 2: case 6: case 7: case 8: case 9: case 0xA: case 0xC: case 0xE: case 0xF:
        case 0x11: case 0x12: case 0x13: case 0x14: case 0x15: case 0x17: case 0x18: case 0x19:
        case 0x1A: case 0x1B: case 0x1C: case 0x1F:
            break;
        default:
            return;
    }
    const auto& all = entities_.all();
    if (eo.entity_index >= all.size()) return;
    const Entity& sender = all[eo.entity_index];
    // CLASS30-READERS: 0x4C5D70 (thunk 0x4067D0) is reached from the class-28 / 31
    // methods only, so the command (class 30, raw_tag 31 here) tells nobody; and a
    // receiver is reached through vt+0x5C, which on the command is 0x5D6B70, not
    // 0x4C9A60.
    if (!sender.alive || (sender.raw_tag != 28 && sender.raw_tag != 31)) return;
    if (is_gang_command(sender, static_cast<std::uint32_t>(eo.entity_index) + 1,
                        &gang_boss_index1_))
        return;
    int human = -1;
    for (std::size_t g = 0; g < gangs_.size() && g < 4; ++g)
        if (gangs_[g].human) human = static_cast<int>(g);
    if (human < 0 || sender.gang == human || sender.gang < 0) return;
    for (std::size_t ri = 0; ri < all.size(); ++ri) {
        const Entity& r = all[ri];
        if (!r.alive || r.gang != human || (r.raw_tag != 28 && r.raw_tag != 31)) continue;
        if (is_gang_command(r, static_cast<std::uint32_t>(ri) + 1, &gang_boss_index1_)) continue;
        if (r.aboard || r.custody) continue;
        if (std::abs(static_cast<int>(r.fine_col) - sender.fine_col) > 5 ||
            std::abs(static_cast<int>(r.fine_row) - sender.fine_row) > 5)
            continue;
        const OrderQueue* q = orders_.queue(ri);
        const Order* o = q ? q->current() : nullptr;
        if (o && o->kind == OrderKind::GoTo && (o->flags & kOrderNoDistract)) continue;
        if (o && o->kind == OrderKind::ReturnToBase) continue;
        const std::uint32_t h = street_look_hash(r.id, sender.id, 0x156u + static_cast<std::uint32_t>(ri));
        if (static_cast<int>(r.intelligence) + static_cast<int>(h % 64u) <= static_cast<int>(sender.stealth))
            continue;
        SeenRival seen;
        seen.looker_index1 = static_cast<std::uint32_t>(ri) + 1;
        seen.seen_index1 = eo.entity_index + 1;
        seen.col = sender.fine_col;
        seen.row = sender.fine_row;
        seen.has_order = true;
        seen.kind = eo.kind;
        seen.dest_col = eo.dest_col;
        seen.dest_row = eo.dest_row;
        seen.target_index1 = eo.target_index1;
        seen.money = eo.money;
        orders_.book_seen_rival(seen);
    }
}

// vt+0x5C of tags 28/31 = 0x4C9A60 (raw vtable reads); the
// gates ahead of its switch (L19-L100): receiver alive; not the sender
// itself; not a GoTo carrying the no-distract bit (+0x100); not on the
// returning-home leg (+0x150 bit 0); vt+0xB0 (0x4E0A60, unread helper
// 0x402748) taken as false; vt+0xA4 (0x5DDD60, in a car) = aboard.
void World::street_look_event(std::size_t ri, std::size_t sender,
                              std::uint32_t target1, int event) {
    auto& all = entities_.all_mutable();
    if (ri >= all.size()) return;
    const Entity& r = all[ri];
    if (!r.alive || (r.raw_tag != 28 && r.raw_tag != 31)) return;
    // CLASS30-READERS: the command's vt+0x5C is 0x5D6B70 (vtable off_781428), not
    // 0x4C9A60: none of this runs for the boss.
    if (is_gang_command(r, static_cast<std::uint32_t>(ri) + 1, &gang_boss_index1_)) return;
    if (ri == sender) return;
    const OrderQueue* q = orders_.queue(ri);
    const Order* o = q ? q->current() : nullptr;
    if (o && o->kind == OrderKind::GoTo && (o->flags & kOrderNoDistract)) return;
    if (o && o->kind == OrderKind::ReturnToBase) return;
    if (r.aboard) return;
    // The tag switch both cases end in (disasm 0x4CA49E-0x4CA4D1 /
    // 0x4CA4B6-0x4CA4D1): 17-20 → 0x4CA5E0(cop) consider-attack, 28/31 →
    // 0x4CA710(t, 0, event), 29 → 0x4CA710(t+0xBC, 0, event).
    // CLASS30-READERS: both jumptables (@0x4CA497 / @0x4C9FB6, range checks @0x4CA487 /
    // @0x4C9FA2) send class 30 to def_4C9B8E: a boss target dispatches nothing.
    const auto dispatch = [&](std::size_t t, std::size_t police_arg) {
        const Entity& te = all[t];
        const int tcls = cls_at(all, t, gang_boss_index1_);
        if (te.raw_tag >= 17 && te.raw_tag <= 20) {
            look_consider_attack(ri, police_arg);
        } else if (tcls == 28 || tcls == 31) {
            look_dispatch(ri, t, 0);
        } else if (tcls == 29) {
            if (te.head_index1 != 0 && te.head_index1 <= all.size())
                look_dispatch(ri, te.head_index1 - 1, 0);
        }
    };
    if (event == 21) {
        // Case 21 (L579-600): vt+0x48 + LookNow, then t = AcquireTarget(0)
        // (a second prune + look), dispatched on t's tag.
        street_look_scan(ri, true, 0, 0);
        const std::uint32_t t1 = street_look_acquire(ri);
        if (t1 == 0) return;
        ++street_look_stats_.event21;
        const Entity& t = all[t1 - 1];
        if (t.raw_tag >= 17 && t.raw_tag <= 20) {
            // 0x4CA5E0(esi): esi = arg_0 = THE DEAD MAN (the
            // register flow runtime-confirmed at the case entry
            // §8) — the boss acts on the corpse's position, kept as read.
            ++street_look_stats_.event21_police;
            sim_log("look: boss id %u event 21 police pick id %u -> consider "
                    "attack on dead id %u", r.id, t.id, all[sender].id);
        }
        dispatch(t1 - 1, sender);
        return;
    }
    if (event != 0) return;
    // Case 0 "threat spotted" (L302-348; disasm 0x4C9F03-0x4C9FB6), sender
    // = the threat the hood's AcquireTarget kept.
    (void)target1;
    ++street_look_stats_.event0;
    if (o && o->kind == OrderKind::GuardLocation) return;   // kind 1 holds
    if (r.arrested) return;                                 // +0x84 bit 7
    const int g = gang_code(r);
    const Entity& a = all[sender];
    if (g != 15) {
        const int v31 = street_look_attack_gang(sender, nullptr);
        // A fight aimed at somebody else: Msg_Fight 0x480700 into my gang's
        // inbox (game+0x24D4[g]) at the threat — persons of another gang
        // and non-persons alike need a clear line from me (0x609200).
        if (v31 != -1 && v31 != g &&
            !(is_person_class(a) && gang_code(a) == g) && look_los(r, a)) {
            TelegramRawEvent ev;
            ev.kind = TelegramKind::Fight;
            ev.reporter_index1 = static_cast<std::uint32_t>(ri) + 1;
            ev.cell_c = a.fine_col;
            ev.cell_r = a.fine_row;
            telegram_feed_.push_raw(ev);
            ++street_look_stats_.fights;
        }
    }
    dispatch(sender, sender);
}

// ---- the event-0 / event-21 consumers ------------------------------
// 0x4CA5E0 consider-attack, 0x4CA710 the interaction dispatch and its
// leaves 0x4CA9D0 / 0x4CABD0 / 0x4CACE0, the tag-28/31 engage builder
// 0x4C8520 over the hood engage 0x6F7360, the counts 0x4C6600 / 0x4C6E00 /
// 0x4C6A10, the armed tests vt+0x148 (0x6F9AA0 hoods / 0x4E0950 heads) and
// the 0x4CB790 → 0x5DBF30 flee (vt+0xF8 is 0x5DBF30 in all three gang
// vtables 0x781878 / 0x77EF60 / 0x77E848, raw reads). Reductions, each
// named at its site: the goal byte comes off the recode's order state; a
// police "group" (+0x88 / the tag-18/20 head's +0x98 / +0x94 list) is the
// live raid squad the officer serves in; the flee goal 5 is the
// OrderSystem::start_flee (0x5DBF30); a crew's +0x114 staff list is the persons
// whose +0xBC (head_index1, ROSTER-LINKS) names the head, in entity order.

namespace {

bool is_gun(std::uint8_t w) {   // 0x6F9AA0: weapon class +0xC4
    return w == 1 || w == 2 || w == 3 || w == 9 || w == 10;
}

}  // namespace

// The goal byte (sub_4033EB()+5) the dispatch family reads off the current
// order (REDUCTION, the mapping): no order → 0 (no goal); aboard →
// 10; Shoot, or a KillPerson whose approach walk ended → 3; KillPerson
// still closing in → 6 (kind 0x1A compiles Tail mode 3
// §3.5); TailPerson → 6; walking → 2; else 1. Goal 5 (Flee) is the
// 0x5DBF30 flee goal (Entity::flee_from1, OrderSystem::start_flee).
// `goal_target1` gets the goal's +8 target (Shoot / Tail).
int World::look_goal(std::size_t i, std::uint32_t* goal_target1) const {
    const auto& all = entities_.all();
    if (goal_target1) *goal_target1 = 0;
    if (i >= all.size()) return 0;
    if (all[i].aboard) return 10;
    const OrderQueue* q = orders_.queue(i);
    const Order* o = q ? q->current() : nullptr;
    if (!o) return 0;
    if (o->kind == OrderKind::Shoot ||
        (o->kind == OrderKind::KillPerson && !movement_.goto_active(i))) {
        if (goal_target1) *goal_target1 = o->target_index1;
        return 3;
    }
    if (o->kind == OrderKind::KillPerson || o->kind == OrderKind::TailPerson) {
        if (goal_target1) *goal_target1 = o->target_index1;
        return 6;
    }
    if (all[i].flee_from1 != 0) return 5;   // the 0x5DBF30 goal (start_flee)
    int dx = 0, dy = 0;
    if (movement_.walk_dir(i, dx, dy) && (dx != 0 || dy != 0)) return 2;
    return 1;
}

bool World::look_los(const Entity& a, const Entity& b) const {   // 0x609200
    return !grid_ || los_clear(*grid_, a.fine_col, a.fine_row, a.sub_x, a.sub_y,
                               b.fine_col, b.fine_row, b.sub_x, b.sub_y);
}

// vt+0x148. Hoods 0x6F9AA0: a gun in hand. Heads 0x4E0950: armed himself
// (the 0x4071A3 short-circuit), else more than half of {him + his staff}
// armed: `(1 + staff) / 2 < armed staff`.
bool World::look_armed(std::size_t i) const {
    const auto& all = entities_.all();
    if (i >= all.size()) return false;
    const Entity& e = all[i];
    if (is_gun(e.weapon)) return true;
    // CLASS30-READERS: vt+0x148 is 0 on the command's vtable (off_781428), so retail
    // never asks him; 0x4E0950's staff majority belongs to 28 / 31 alone.
    const int cls = cls_at(all, i, gang_boss_index1_);
    if (cls != 28 && cls != 31) return false;
    const std::uint32_t me1 = static_cast<std::uint32_t>(i) + 1;
    int n = 1, armed = 0;
    for (const Entity& m : all) {
        if (m.kind != EntityKind::Person || !m.alive || m.head_index1 != me1)
            continue;
        ++n;
        if (is_gun(m.weapon)) ++armed;
    }
    return n / 2 < armed;
}

// 0x4C6600 (ecx = the counter): gang-g men (tags 28/29/31) around me. My
// cell a building (GetType 1..10) → the occupants of my own cell only;
// else the road cells (GetType 0) of the 21x21 square with a clear line
// from each man to me. I am counted too. Gang 15 → 0. The dead are out
// of the tag set (the corpse conversion, goal 4); riders
// are off the cell chains (0x712810).
int World::look_gang_near(std::size_t i, int g) const {
    if (g == 15 || !grid_) return 0;
    const auto& all = entities_.all();
    const Entity& me = all[i];
    const std::size_t w = grid_->width() * 5u;
    int n = 0;
    const auto chain = [&](int col, int row, bool los) {
        if (col < 0 || row < 0) return;
        const std::size_t key = static_cast<std::size_t>(row) * w +
                                static_cast<std::size_t>(col);
        if (static_cast<std::size_t>(col) >= w || key >= look_cell_head_.size())
            return;
        for (std::uint32_t k1 = look_cell_head_[key]; k1 != 0;
             k1 = look_cell_next_[k1 - 1]) {
            const Entity& c = all[k1 - 1];
            if (c.aboard || !c.alive) continue;
            // CLASS30-READERS: 0x4C6600 compares 1Ch / 1Dh / 1Fh (@0x4C667E-@0x4C6688,
            // @0x4C671D-@0x4C6727): the command is not counted.
            if (!gang_class(all, k1 - 1, gang_boss_index1_)) continue;
            if (los && !look_los(c, me)) continue;
            if (gang_code(c) == g) ++n;
        }
    };
    const Cell* mc = grid_->at(me.fine_col, me.fine_row);
    if (!mc) return 0;
    if (mc->type >= 1 && mc->type <= 10) {
        chain(me.fine_col, me.fine_row, false);
        return n;
    }
    for (int x = me.fine_col - 10; x <= me.fine_col + 10; ++x)
        for (int y = me.fine_row - 10; y <= me.fine_row + 10; ++y) {
            if (x < 0 || y < 0) continue;
            const Cell* c = grid_->at(static_cast<std::uint32_t>(x),
                                      static_cast<std::uint32_t>(y));
            if (c && c->type == 0) chain(x, y, true);
        }
    return n;
}

// The lawyer exemption both police counts carry: with a lawyer at
// employer+0x48C (the gang's tag-27 man) an officer on the gang's payroll
// (0x75D390 → the officer's flag A, core/police/payroll.h) is not counted.
bool World::look_lawyer_shields(int g, const Entity& officer) const {
    if (g < 0 || g > 3 || !(officer.payroll_flags & (1u << static_cast<unsigned>(g))))
        return false;
    for (const Entity& e : entities_.all())
        if (e.kind == EntityKind::Person && e.raw_tag == 27 && e.alive &&
            e.gang == g)
            return true;
    return false;
}

// The officer's group: +0x88 on a tag-17/19 man, the tag-18/20 head
// itself. REDUCTION: the recode's police groups are the live raid squads
// (retail's details are off the pool while +0x88 is set — raid_squad.h).
const RaidSquad* World::look_police_group(std::size_t i) const {
    for (const RaidSquad& sq : raid_squads_.squads())
        for (const RaidSquadMember& m : sq.members)
            if (m.index1 == i + 1) return &sq;
    return nullptr;
}

// 0x4C6E00(pos = my +4): police around me, radius 5 — tags 17/19 only in a
// group (+0x88), 18/20 always; a clear line from the officer; the lawyer
// exemption on 17/18 (FBI 19/20 never). My cell a building → my own cell
// with no line test.
int World::look_police_near(std::size_t i) const {
    if (!grid_) return 0;
    const auto& all = entities_.all();
    const Entity& me = all[i];
    const int g = gang_code(me);
    const std::size_t w = grid_->width() * 5u;
    int n = 0;
    const auto chain = [&](int col, int row, bool los) {
        if (col < 0 || row < 0 || static_cast<std::size_t>(col) >= w) return;
        const std::size_t key = static_cast<std::size_t>(row) * w +
                                static_cast<std::size_t>(col);
        if (key >= look_cell_head_.size()) return;
        for (std::uint32_t k1 = look_cell_head_[key]; k1 != 0;
             k1 = look_cell_next_[k1 - 1]) {
            const Entity& c = all[k1 - 1];
            if (c.aboard || !c.alive || c.raw_tag < 17 || c.raw_tag > 20) continue;
            const bool in_group = c.raw_tag == 18 || c.raw_tag == 20 ||
                                  look_police_group(k1 - 1) != nullptr;
            if (!in_group) continue;
            if (c.raw_tag <= 18 && look_lawyer_shields(g, c)) continue;
            if (los && !look_los(c, me)) continue;
            ++n;
        }
    };
    const Cell* mc = grid_->at(me.fine_col, me.fine_row);
    if (!mc) return 0;
    if (mc->type >= 1 && mc->type <= 10) {
        chain(me.fine_col, me.fine_row, false);
        return n;
    }
    for (int x = me.fine_col - 5; x <= me.fine_col + 5; ++x)
        for (int y = me.fine_row - 5; y <= me.fine_row + 5; ++y) {
            if (x < 0 || y < 0) continue;
            const Cell* c = grid_->at(static_cast<std::uint32_t>(x),
                                      static_cast<std::uint32_t>(y));
            if (c && c->type == 0) chain(x, y, true);
        }
    return n;
}

// 0x4C6A10(my pos): is any officer watching me? My current order
// aggressive (+0x0C bit 1) → no. The group my current order targets (the
// order +0x1C target's +0x88 / itself) is ignored, and so is a shielded
// officer; my cell a building → my own cell; else radius 10 with a clear
// line. Officers outside a group carry +0x88 == 0, which equals the "no
// police target" group value — so a lone constable is never a watcher
// (kept as read).
bool World::look_police_watch(std::size_t i) const {
    if (!grid_ || i >= entities_.size()) return false;
    const Entity& me = entities_.all()[i];
    return look_police_watch_at(i, me.fine_col, me.fine_row, me.sub_x, me.sub_y);
}

// DOOR-ANCHOR-B: 0x4C6A10 (thunk 0x403F44) takes the position as its argument; the
// business execs' walk-in arrivals pass the order's dest +0x14 (0x4D3290 L84, 0x4D3AB0 L89,
// 0x4D2950 L85), the throw arms the man's own +4. The line test runs from the officer to that
// point (0x407C1B = 0x609200).
bool World::look_police_watch_at(std::size_t i, int col, int row, int sub_x, int sub_y) const {
    if (!grid_ || i >= entities_.size()) return false;
    const auto& all = entities_.all();
    Entity me = all[i];
    me.fine_col = static_cast<std::uint16_t>(col);
    me.fine_row = static_cast<std::uint16_t>(row);
    me.sub_x = static_cast<std::int8_t>(sub_x);
    me.sub_y = static_cast<std::int8_t>(sub_y);
    const OrderQueue* q = orders_.queue(i);
    const Order* o = q ? q->current() : nullptr;
    if (o && (o->flags & kOrderAggressive)) return false;
    const RaidSquad* ignore = nullptr;
    std::size_t ignore_head = static_cast<std::size_t>(-1);
    if (o && o->target_index1 != 0 && o->target_index1 <= all.size()) {
        const Entity& t = all[o->target_index1 - 1];
        if (t.raw_tag == 17 || t.raw_tag == 19)
            ignore = look_police_group(o->target_index1 - 1);
        else if (t.raw_tag == 18 || t.raw_tag == 20)
            ignore_head = o->target_index1 - 1;
    }
    const int g = gang_code(me);
    const std::size_t w = grid_->width() * 5u;
    const auto watcher = [&](std::size_t k, bool los) {
        const Entity& c = all[k];
        if (c.aboard || !c.alive || c.raw_tag < 17 || c.raw_tag > 20) return false;
        if (c.raw_tag == 17 || c.raw_tag == 19) {
            const RaidSquad* grp = look_police_group(k);
            if (grp == ignore) return false;   // incl. both null
        } else if (k == ignore_head) {
            return false;
        }
        if (c.raw_tag <= 18 && look_lawyer_shields(g, c)) return false;
        return !los || look_los(c, me);
    };
    const auto chain = [&](int col, int row, bool los) {
        if (col < 0 || row < 0 || static_cast<std::size_t>(col) >= w) return false;
        const std::size_t key = static_cast<std::size_t>(row) * w +
                                static_cast<std::size_t>(col);
        if (key >= look_cell_head_.size()) return false;
        for (std::uint32_t k1 = look_cell_head_[key]; k1 != 0;
             k1 = look_cell_next_[k1 - 1])
            if (watcher(k1 - 1, los)) return true;
        return false;
    };
    const Cell* mc = grid_->at(me.fine_col, me.fine_row);
    if (!mc) return false;
    if (mc->type >= 1 && mc->type <= 10) return chain(me.fine_col, me.fine_row, false);
    for (int x = me.fine_col - 10; x <= me.fine_col + 10; ++x)
        for (int y = me.fine_row - 10; y <= me.fine_row + 10; ++y) {
            if (x < 0 || y < 0) continue;
            const Cell* c = grid_->at(static_cast<std::uint32_t>(x),
                                      static_cast<std::uint32_t>(y));
            if (c && c->type == 0 && chain(x, y, true)) return true;
        }
    return false;
}

// 0x6F7360 (the hood vt+0x14C; also the head's own engage inside 0x4C8520):
// +0x84 bit 7 clear, alive, vt+0xB4 == -1 (not already in a Shoot goal), a
// target, a gun (0x6F9AA0's set), and the top goal neither Shoot (3) nor
// Vehicle (10) → the Shoot goal is pushed on the current order (a bare host
// order when there is none) and the walk restarts (vt+0x80).
void World::look_engage_one(std::size_t i, std::size_t target) {
    const auto& all = entities_.all();
    if (i >= all.size() || target >= all.size()) return;
    const Entity& e = all[i];
    if (e.arrested || !e.alive || e.kind != EntityKind::Person) return;
    if (street_look_attack_gang(i, nullptr) != -1) return;
    if (!is_gun(e.weapon)) return;
    const int goal = look_goal(i, nullptr);
    if (goal == 3 || goal == 10) return;
    orders_.engage(i, static_cast<std::uint32_t>(target) + 1, all[target].id);
    ++street_look_stats_.engages;
}

// vt+0x14C. Tag 29: 0x6F7360 directly. Tags 28/31: 0x4C8520 — +0x84 bit 7
// or no target → nothing; the candidate set is the target's GROUP (police
// 17/19: the +0x88 group's head and +0x98 / FBI +0x94 list; 18/20: itself
// as head; 28 itself, 29 its +0xBC boss, 31 itself when it heads its own
// crew else its +0xBC — each through my vt+0x44; any other target alone,
// untested), at most 10 (retail's local array; the bound check against the
// return address lets an 11th through, not kept). I engage the first; my
// staff are handed the candidates round-robin from the second.
void World::look_engage(std::size_t i, std::uint32_t target1) {
    auto& all = entities_.all_mutable();
    if (i >= all.size() || target1 == 0 || target1 > all.size()) return;
    const Entity& me = all[i];
    // CLASS30-READERS: vt+0x14C is 0 on the command's vtable (off_781428).
    if (is_gang_command(me, static_cast<std::uint32_t>(i) + 1, &gang_boss_index1_)) return;
    if (me.raw_tag == 29) {
        look_engage_one(i, target1 - 1);
        return;
    }
    if (me.raw_tag != 28 && me.raw_tag != 31) return;
    if (me.arrested) return;
    const std::size_t a = target1 - 1;
    const Entity& t = all[a];
    // CLASS30-READERS: the jumptable @0x4C8562 lists class 30 with "default, cases
    // 21-27,30" (the target alone) and reads the class byte, so a raw-28 lieutenant
    // record is its case 31.
    const int tcls = cls_at(all, a, gang_boss_index1_);
    std::vector<std::size_t> cand;
    const auto add_valid = [&](std::size_t k) {
        if (cand.size() < 10 && street_look_valid(me, all[k])) cand.push_back(k);
    };
    // ROSTER-LINKS: 0x4C8520 @0x4C8585-@0x4C8591: case 31 takes himself when his
    // +0xC0 names himself (the recode's lieutenant keeps crew_leader_index1 0 or himself),
    // else falls into case 29, +0xBC (head_index1); a zero head skips (@0x4C8599). The walk
    // is the head's +0x114 (@0x4C85B7).
    std::size_t head = static_cast<std::size_t>(-1);
    const auto a1 = static_cast<std::uint32_t>(a) + 1;
    if (tcls == 28) head = a;
    else if (tcls == 31 && (t.crew_leader_index1 == 0 || t.crew_leader_index1 == a1)) head = a;
    else if ((tcls == 29 || tcls == 31) && t.head_index1 != 0 && t.head_index1 <= all.size())
        head = t.head_index1 - 1;
    if (head != static_cast<std::size_t>(-1)) {
        add_valid(head);
        const std::uint32_t h1 = static_cast<std::uint32_t>(head) + 1;
        for (std::size_t k = 0; k < all.size(); ++k)
            if (all[k].kind == EntityKind::Person && all[k].head_index1 == h1)
                add_valid(k);
    } else if (t.raw_tag >= 17 && t.raw_tag <= 20) {
        const RaidSquad* grp = look_police_group(a);
        if (grp) {
            for (const RaidSquadMember& m : grp->members)
                if (m.index1 != 0 && m.index1 <= all.size()) add_valid(m.index1 - 1);
        } else {
            cand.push_back(a);   // no group: the target alone, untested
        }
    } else {
        cand.push_back(a);
    }
    if (cand.empty()) return;
    look_engage_one(i, cand[0]);
    std::size_t k = cand.size() > 1 ? 1 : 0;
    const std::uint32_t me1 = static_cast<std::uint32_t>(i) + 1;
    for (std::size_t s = 0; s < all.size(); ++s) {
        if (all[s].kind != EntityKind::Person || all[s].head_index1 != me1)
            continue;
        look_engage(s, static_cast<std::uint32_t>(cand[k]) + 1);
        if (++k >= cand.size()) k = 0;
    }
}

// The kind-26 order 0x4CA5E0 / 0x4CA9D0 case 9 / 0x4CACE0 build: +0x1C =
// the target, +0x14..+0x19 = his position, +0x0C |= 2 (aggressive), set
// through Person_SetOrder 0x4C8A70 (the current order is abandoned).
void World::look_kill_order(std::size_t i, std::size_t target) {
    const Entity& t = entities_.all()[target];
    Order o;
    o.kind = OrderKind::KillPerson;
    o.flags = kOrderAggressive;
    o.dest_col = t.fine_col;
    o.dest_row = t.fine_row;
    o.dest_sub_x = t.sub_x;
    o.dest_sub_y = t.sub_y;
    o.target_id = t.id;
    o.target_index1 = static_cast<std::uint32_t>(target) + 1;
    orders_.set_order(i, o);
    ++street_look_stats_.kill_orders;
    sim_log("look: id %u kill order on id %u (tag %u) at %u,%u",
            entities_.all()[i].id, t.id, t.raw_tag, t.fine_col, t.fine_row);
}

// 0x4CA5E0 (this = the head, a = the officer; or, from case 21, the dead
// man): no clear line to a → nothing. Armed (vt+0x148) and 5*(my men near
// me / 4) > the police near me (0x4C6600 / 0x4C6E00) → a kind-26 Kill on a
// unless the current order already is one; otherwise 0x4CB790, the flee.
void World::look_consider_attack(std::size_t i, std::size_t a) {
    const auto& all = entities_.all();
    if (i >= all.size() || a >= all.size()) return;
    const Entity& me = all[i];
    if (!look_los(me, all[a])) return;
    if (look_armed(i) &&
        5 * (look_gang_near(i, gang_code(me)) / 4) > look_police_near(i)) {
        const OrderQueue* q = orders_.queue(i);
        const Order* o = q ? q->current() : nullptr;
        if (o && o->kind == OrderKind::KillPerson) return;
        look_kill_order(i, a);
        return;
    }
    look_flee_crew(i, a);
}

// 0x4CB790: the current order a GoTo with the no-distract bit (+0x100) →
// nothing. Otherwise the host GoTo (+0x0C |= 0x110: planned + no-distract)
// takes the current slot, and unless I ride (vt+0xA4) I flee from a
// (0x5DBF30) and so does every man on my staff (their vt+0xF8 = the same
// 0x5DBF30). The flee goal is the OrderSystem::start_flee (The one 0x5DBF30
// port): its gates (already fleeing,
// 0x6064C0 inside a building), the 0x608010 / 0x608050 away direction, the
// preempting goal over the current order and the 960-fine-unit end
// (tick_choreography). For me it lands on the host just set; for my staff
// on their current orders, which resume when the run ends.
// REDUCTION: retail's host dest words stay 0 (v8 = v9 = 0, nothing in
// 0x4CB790 fills them); the recode aims the host at the goal's own end
// point (flee_dest), so the host completes where the run stops — at my own
// cell when no goal follows (a building cell), so it completes at once.
void World::look_flee_crew(std::size_t i, std::size_t a) {
    const auto& all = entities_.all();
    const OrderQueue* q = orders_.queue(i);
    const Order* o = q ? q->current() : nullptr;
    if (o && o->kind == OrderKind::GoTo && (o->flags & kOrderNoDistract)) return;
    Order h;
    h.kind = OrderKind::GoTo;
    h.flags = static_cast<std::uint16_t>(kOrderPlanned | kOrderNoDistract);
    int col = all[i].fine_col, row = all[i].fine_row;
    if (!all[i].aboard) orders_.flee_dest(all[i], all[a], col, row);
    h.dest_col = static_cast<std::uint16_t>(col);
    h.dest_row = static_cast<std::uint16_t>(row);
    orders_.set_order(i, h);
    if (all[i].aboard) return;   // vt+0xA4: riding → the host only
    if (orders_.start_flee(i, a, entities_, movement_)) ++street_look_stats_.flees;
    const std::uint32_t me1 = static_cast<std::uint32_t>(i) + 1;
    for (std::size_t s = 0; s < all.size(); ++s) {
        const Entity& m = all[s];
        if (m.kind != EntityKind::Person || !m.alive || m.head_index1 != me1)
            continue;
        if (orders_.start_flee(s, a, entities_, movement_)) ++street_look_stats_.flees;
    }
    sim_log("look: id %u flees id %u with his crew", all[i].id, all[a].id);
}

// The bias byte the three leaves share (0x4CA9D0 / 0x4CABD0 / 0x4CACE0):
// current order GoTo / Patrol → 2, any other → 1, none → 0; aggressive
// (+0x0C bit 1) → -1; my resistance toward the other gang (0x5A4400 >
// 0x80) → +1; intelligence +0x80 > 0x20 → -1; then min(·, 3) on the BYTE —
// 0 - 1 wraps to 255 and clamps to 3, kept as read.
std::uint8_t World::look_order_bias(std::size_t i, int other_gang) const {
    const Entity& me = entities_.all()[i];
    const OrderQueue* q = orders_.queue(i);
    const Order* o = q ? q->current() : nullptr;
    std::uint8_t v = 0;
    if (o) {
        v = (o->kind == OrderKind::GoTo || o->kind == OrderKind::Patrol) ? 2 : 1;
        if (o->flags & kOrderAggressive) --v;
    }
    if (other_gang >= 0 && other_gang <= 3) {
        const std::size_t h = static_cast<std::size_t>(other_gang);
        const int res = (static_cast<int>(me.attitude_hostility[h]) -
                         static_cast<int>(me.attitude_fear[h]) + 256) >> 1;
        if (static_cast<std::uint8_t>(res) > 0x80u) ++v;
    } else {
        // 0x5A4400 on gang 15 reads past the four-entry pair — the recode
        // takes the neutral 128 (no bump).
    }
    if (me.intelligence > 0x20u) --v;
    if (v > 3u) v = 3;
    return v;
}

// 0x4CA710(this, a2, a3 = 0, a4) — both 0x4C9A60 sites pass a3 = 0 (so v17
// / v18 = 3 never arise) and a4 = 0 (case 0 pushes its event byte, 0;
// case 21 pushes 0 — disasm 0x4CA4AF / 0x4CA4C7), so the leaves run their
// a3 = 0 arm. v15 = no officer watching me (0x4C6A10) or a2
// is attacking my gang. My state v4: a kind-26 current order → 0, else
// goal 3 → 0, 5 → 1, 6 → 3 (v16 = tailing a2), anything else 2 (no order
// → 2). His state v18: goal 3 → 0, 5 → 1, else 2.
void World::look_dispatch(std::size_t i, std::size_t a2, int event) {
    auto& all = entities_.all_mutable();
    if (i >= all.size() || a2 >= all.size()) return;
    const Entity& me = all[i];
    const Entity& him = all[a2];
    const int v7 = street_look_attack_gang(a2, nullptr);
    bool v15 = !look_police_watch(i);
    if (v7 != 15 && gang_code(me) == v7) v15 = true;
    std::uint8_t v4 = 2;
    bool v16 = false;
    const OrderQueue* q = orders_.queue(i);
    const Order* o = q ? q->current() : nullptr;
    if (o) {
        if (o->kind == OrderKind::KillPerson) {
            v4 = 0;   // kind 26, read before the goal
        } else {
            std::uint32_t gt1 = 0;
            const int goal = look_goal(i, &gt1);
            if (goal == 3) v4 = 0;
            else if (goal == 5) v4 = 1;
            else if (goal == 6) {
                v4 = 3;
                v16 = gt1 == a2 + 1;
            }
        }
    }
    std::uint8_t v18 = 2;
    {
        const int hg = look_goal(a2, nullptr);
        if (hg == 3) v18 = 0;
        else if (hg == 5) v18 = 1;
    }
    if (!v15) return;
    if (gang_code(him) == gang_code(me)) {
        // My own man: busy (v4 != 0) → vt+0x14C(AcquireTarget(0)).
        if (v4 != 0) look_engage(i, street_look_acquire(i));
        return;
    }
    const auto leaf_9d0 = [&]() {   // 0x4CA9D0(a2, a3 = event)
        const int v5 = street_look_attack_gang(a2, nullptr);
        if (gang_code(me) != 15 && v5 != 15 && v5 != -1) {
            TelegramRawEvent ev;   // Msg_Fight 0x480700 at a2
            ev.kind = TelegramKind::Fight;
            ev.reporter_index1 = static_cast<std::uint32_t>(i) + 1;
            ev.cell_c = all[a2].fine_col;
            ev.cell_r = all[a2].fine_row;
            telegram_feed_.push_raw(ev);
            ++street_look_stats_.fights;
        }
        const int hgang = gang_code(all[a2]);
        const std::uint8_t b = look_order_bias(i, hgang);
        const std::uint8_t v8 = static_cast<std::uint8_t>(
            look_gang_near(i, gang_code(all[i])) + 1 + b -
            look_gang_near(i, hgang));
        // a3 = event: 0 → engage at >= 4; 3/4 → engage at >= 3 else flee;
        // 9 → a kind-26 Kill. Only events 0 / 21 reach here (21 = default:
        // nothing).
        if (event == 0 && v8 >= 4u && look_armed(i))
            look_engage(i, static_cast<std::uint32_t>(a2) + 1);
    };
    const auto leaf_bd0 = [&]() {   // 0x4CABD0(a3 = a2): a fleeing target
        const std::uint8_t b = look_order_bias(i, gang_code(all[a2]));
        int followers = 0;   // a2 +0x120: his follower count
        const std::uint32_t h1 = static_cast<std::uint32_t>(a2) + 1;
        for (const Entity& m : all)
            if (m.kind == EntityKind::Person && m.alive && m.head_index1 == h1)
                ++followers;
        const std::uint8_t r = static_cast<std::uint8_t>(
            b - (followers + 1) + look_gang_near(i, gang_code(all[i])) + 1);
        if (r >= 3u) {   // a kind-29 Tail on him (no aggressive bit)
            Order t;
            t.kind = OrderKind::TailPerson;
            t.target_id = all[a2].id;
            t.target_index1 = static_cast<std::uint32_t>(a2) + 1;
            orders_.set_order(i, t);
            ++street_look_stats_.tail_orders;
        }
    };
    const auto leaf_ce0 = [&]() {   // 0x4CACE0(a2): neither side fighting
        const int hgang = gang_code(all[a2]);
        const int lg = gang_code(all[i]);
        if (lg > 3 || hgang > 3 || static_cast<std::size_t>(lg) >= gangs_.size())
            return;
        // employer +0x4BB[his gang] > 1: cease-fire, aggression or war.
        if (gangs_[static_cast<std::size_t>(lg)].stance[static_cast<std::size_t>(hgang)] <= 1)
            return;
        const std::uint8_t b = look_order_bias(i, hgang);
        const std::uint8_t v = static_cast<std::uint8_t>(
            b - look_gang_near(i, hgang) + look_gang_near(i, lg) + 1);
        if (v >= 3u && look_armed(i)) look_kill_order(i, a2);
    };
    switch (v4) {
    case 0:   // I am fighting
        if (v18 == 0) leaf_9d0();
        else if (v18 == 1) leaf_bd0();
        return;
    case 2:   // I am about something else
        if (v18 == 0) leaf_9d0();
        else if (v18 == 2) leaf_ce0();
        return;
    case 3:   // I am tailing: only a fighter I am not tailing
        if (!v16 && v18 == 0) leaf_9d0();
        return;
    default:  // v4 == 1 (fleeing): nothing
        return;
    }
}

void World::debug_street_look_ring(std::size_t li) {
    street_look_index();
    if (li < entities_.size()) street_look_scan(li, true, 0, 0);
}

void World::debug_street_look_event(std::size_t ri, std::size_t sender,
                                    int event) {
    street_look_index();
    if (ri < entities_.size() && sender < entities_.size())
        street_look_event(ri, sender, static_cast<std::uint32_t>(sender) + 1,
                          event);
}

// The per-heavy-tick pass (the person brains' cadence; the base executor
// 0x5D2740 runs for every person each such tick).
void World::run_street_looks() {
    if (!grid_) return;
    auto& all = entities_.all_mutable();
    // (1) 0x6F84B0 L289-292: a hood's death sends boss.vt+0x5C(dead, 21)
    // after clearing the dead man's threat slots. The recode's death sites
    // are spread over several systems, so the death is swept here on the
    // same tick (the reap_dead_weapons precedent).
    if (look_alive_prev_.size() < all.size()) {
        const std::size_t old = look_alive_prev_.size();
        look_alive_prev_.resize(all.size());
        for (std::size_t i = old; i < all.size(); ++i)
            look_alive_prev_[i] = all[i].alive ? 1 : 0;
    }
    std::vector<std::pair<std::size_t, std::size_t>> deaths;
    for (std::size_t i = 0; i < all.size(); ++i) {
        Entity& e = all[i];
        const std::uint8_t now = e.alive ? 1 : 0;
        if (look_alive_prev_[i] && !now && e.kind == EntityKind::Person) {
            e.threat_count = 0;
            if (e.raw_tag == 29 && e.head_index1 != 0 && e.head_index1 <= all.size())
                deaths.push_back({e.head_index1 - 1, i});   // 0x6F84B0 L279: +0xBC
        }
        look_alive_prev_[i] = now;
    }
    // (2) the cooldown decay (0x5D2740 L436-449), every person.
    for (Entity& e : all) {
        if (e.kind != EntityKind::Person || !e.alive) continue;
        for (std::uint8_t& c : e.seen_cooldown)
            if (c) --c;
    }
    street_look_index();
    for (const auto& [boss, dead] : deaths)
        street_look_event(boss, dead, 0, 21);
    // (3) the lookers' cadences.
    for (std::size_t i = 0; i < all.size(); ++i) {
        Entity& e = all[i];
        if (e.kind != EntityKind::Person || !e.alive || e.custody) continue;
        // CLASS30-READERS: the command's vt+0x4C tick is 0x6D7C80 (the base executor
        // 0x460AE0, then his lists' members), with no street look of its own.
        if (!gang_class(all, i, gang_boss_index1_) || gang_code(e) == 15) continue;
        if (e.aboard) { ++e.look_tick; continue; }   // goal 10: no scan
        const OrderQueue* q = orders_.queue(i);
        const Order* o = q ? q->current() : nullptr;
        const bool shoot = o && (o->kind == OrderKind::Shoot ||
                                 (o->kind == OrderKind::KillPerson &&
                                  !movement_.goto_active(i)));
        if (shoot) { ++e.look_tick; continue; }   // goal 3 (retarget unported)
        if (o && o->kind == OrderKind::TailPerson) {
            // Goal 6 (0x6F22D0 @0x6F590A / 0x4C3DD0 @0x4C402B): tick % 12.
            if (look_t(e) % 12 == 0) street_look_scan(i, true, 0, 0);
            ++e.look_tick;
            continue;
        }
        if (e.raw_tag != 29) { ++e.look_tick; continue; }   // 0x4C3DD0: 6/7 only
        int dx = 0, dy = 0;
        std::uint32_t pick = 0;
        if (movement_.walk_dir(i, dx, dy) && (dx != 0 || dy != 0)) {
            // Goal 2 (L573-628): ((tick + 16) & 31) == 0 → look-ahead along
            // goal+8/+9; (tick & 63) == 0 → AcquireTarget(0); the base
            // executor's +1 follows (sub_405795).
            if (((look_t(e) + 16) & 31) == 0) street_look_scan(i, false, dx, dy);
            if ((look_t(e) & 63) == 0) pick = street_look_acquire(i);
            ++e.look_tick;
        } else {
            // Goal 1 (L519-571): ++tick; & 31 → ring; & 63 → AcquireTarget;
            // the unchanged Stop goal falls to LABEL_964 → the base
            // executor's own ++ (0x5D2740 L505): +2 per person tick, kept.
            ++e.look_tick;
            if ((look_t(e) & 31) == 0) street_look_scan(i, true, 0, 0);
            if ((look_t(e) & 63) == 0) pick = street_look_acquire(i);
            ++e.look_tick;
        }
        // A tag-29 hood hands the pick to his boss: boss.vt+0x5C(pick, 0)
        // (L552-557 / L616-621; the sender slot carries the threat).
        if (pick != 0 && e.head_index1 != 0 && e.head_index1 <= all.size())
            street_look_event(e.head_index1 - 1, pick - 1, pick, 0);   // +0xBC
    }
}

}  // namespace goc::core
