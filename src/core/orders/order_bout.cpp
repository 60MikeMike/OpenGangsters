// Goal 13, the close-combat exchange. The phase
// machine is 0x5D2740 L2708-2735 + L3387-3658, the hood arm 0x6F22D0 case 0xD
// (L4001), the notifies 13/17/18/19 the interact 0x5D6B70, the starters 0x4E0C90
// (group brawl), 0x4E0620 (a gang person's vt+0xA8), 0x5DE3B0 (everyone else's)
// and the re-target 0x4E1260. It runs whenever the Cart and hit tables are loaded
// (bout_ready); without them bouts_ stays empty and tick_bouts never draws.
//
// Nothing here kills: the goal end only copies the outcome into p+0x64 bits
// 20-21 (Entity::beaten). A downed loser gets up and walks away.
#include <algorithm>
#include <cstdlib>

#include "core/entity/person_class.h"
#include "core/fire/fire_system.h"
#include "core/orders/order_system.h"

namespace goc::core {
namespace {

using namespace bout_word;

// The recode's life-state read of the 0x38000000 mask at 0x5D2740 L2716: dead,
// burning, in custody and off the map all end the fight on the survivor's side.
// RAID-RECLASS stage 3: the mask carries no +0x84 bit 0x80, so a command the
// raid holds standing (arrested, no escort) still fights; the escorted man is frozen.
bool fighter_valid(const std::vector<Entity>& all, std::uint32_t index1) {
    if (index1 == 0 || index1 > all.size()) return false;
    const Entity& e = all[index1 - 1];
    return e.kind == EntityKind::Person && e.on_map() && (!e.arrested || e.held_standing) &&
           !e.burning;
}

// CLASS30-READERS: the classes whose vtables carry the gang-person slots (vt+0x80
// 0x6F65C0, vt+0xA8 0x4E0620, the 0x6F22D0 goal-13 arm). The command object (class
// 30, vtable off_781428) has the base person's: vt+0xA8 0x5DE3B0, vt+0x80 0x5D7110.
bool hood_class(const Entity& e, std::uint32_t index1, const GangCommands* cmd) {
    return field_class(person_class(e, index1, cmd));
}

// Retail has no cap, and two fighters whose hit chance rounds to 0 would trade
// misses for ever. The owner's rule is that every fight ends, so this is the
// recode's own bound, not a retail number: the longest captured fight is 89
// updates (t2305000..178), and at this cap the goal pops as if re-target failed.
constexpr std::uint16_t kBoutUpdateCap = 2048;

// Recode-only phase: the Stop goal 0x5DE580 pushes while the loser gets up.
constexpr std::uint8_t kBoutRecover = 9;
// Phase 7's approach (0x5D2740 L3567-3590): 4 px a person update, stopping 10 px
// out. The same stride is used for 0x466240's walk goal, whose real stride is
// the walk row's (the mover's), which a pinned fighter does not run: reduction.
constexpr int kBoutStride = 4;
constexpr int kBoutReach = 10;

// bout_add_px, unless the step would take him off a cell he can walk onto one
// nobody can (or off the map). Retail's steps carry no such test: phase 7 adds
// its step raw (0x5D2740 L3572-3590: the add, 0x609A00's carry, the two cells'
// leave / enter hooks), and the walk goal 2 that 0x466240 pushes was not read.
// A recode walker cannot leave such a cell again, so the step is refused: the
// recode's choice. False = he did not move.
bool bout_step(Entity& e, int sx, int sy, const MovementSystem& movement) {
    if (sx == 0 && sy == 0) return true;
    int x = 96 * static_cast<int>(e.fine_col) + e.sub_x + sx;
    int y = 96 * static_cast<int>(e.fine_row) + e.sub_y + sy;
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    const int c = x / 96, r = y / 96;
    if ((c != e.fine_col || r != e.fine_row) && movement.walkable(e.fine_col, e.fine_row) &&
        !movement.walkable(c, r))
        return false;
    bout_add_px(e, sx, sy);
    return true;
}

}  // namespace

BoutRecord* OrderSystem::bout_of(std::size_t i) {
    auto it = std::lower_bound(
        bouts_.begin(), bouts_.end(), static_cast<std::uint32_t>(i),
        [](const BoutRecord& r, std::uint32_t k) { return r.self < k; });
    return it != bouts_.end() && it->self == i ? &*it : nullptr;
}
const BoutRecord* OrderSystem::bout_of(std::size_t i) const {
    return const_cast<OrderSystem*>(this)->bout_of(i);
}

// vt+0xB0 0x5DE500: is the top goal 13? (The walk goal on top hides it.)
bool OrderSystem::in_close_combat(std::size_t i) const {
    const BoutRecord* r = bout_of(i);
    return r && r->phase != kBoutRecover && r->top_is_13();
}

bool OrderSystem::bout_holds_orders(std::size_t i) const {
    const BoutRecord* r = bout_of(i);
    return r && (r->phase != kBoutRecover || r->cart_row != 0);
}

BoutTables OrderSystem::bout_tables(const MovementSystem& m) const {
    BoutTables t;
    t.cart = world_.cart;
    t.hit = world_.combat;
    t.actions = m.actions();
    t.shapes = m.anim_shapes().empty() ? nullptr : &m.anim_shapes();
    return t;
}

// vt+0x80 with goal 13 on top: the hood slot 0x6F65C0, then 0x5D7110 case 0xD
// (05D/005D7110.txt L62-66, L308-373). One draw each call (0x296). In phase 7 with
// an opponent he runs (action 1) in a set picked by class: police and F.B.I. their
// weapon byte +0x73; a hood set 0 when +0xB8 bit 1 is set (his last order ended,
// 0x4C5D70), else 11 when Fists <= Knives or she is a woman (+0x28 bit 0), else
// rng(0x297) between 5 and 4; anyone else 0. Otherwise he stands, frame 0.
// Not modelled: the 0x296 draw's clear of +0x64 bit 7, set 7 for +0x64 bit 18, and
// the facing 0x5D7A50 writes at the end.
void OrderSystem::bout_refresh(std::size_t i, MovementSystem& movement, IRng& rng) {
    auto& all = world_.store->all_mutable();
    const BoutRecord* r = bout_of(i);
    if (!r || i >= all.size()) return;
    Entity& e = all[i];
    (void)rng.next_u32();   // 0x296
    const int cls = person_class(e, static_cast<std::uint32_t>(i) + 1, world_.gang_command);
    if (field_class(cls) && e.weapon == e.anim_set) e.anim_set = 0;   // 0x6F65C0
    e.frame = 0;
    if (r->phase == 7 && r->opp1 != 0) {
        e.action = 1;
        // 0x5D7110 L315 switches on the class byte: the command (30) takes the
        // default arm, set 0 (CLASS30-READERS).
        switch (cls) {
            case 17: case 18: case 19: case 20:
                e.anim_set = e.police_stats[3];
                break;
            case 28: case 29: case 31:
                if (e.order_ended) e.anim_set = 0;
                else if (e.skills_aux[1] <= e.skills_aux[4] || (e.gender & 1) != 0) e.anim_set = 11;
                else e.anim_set = (rng.next_u32() & 1u) == 0 ? 5 : 4;   // 0x297
                break;
            default:
                e.anim_set = 0;
                break;
        }
    } else {
        e.action = 2;
    }
    if (movement.actions()) e.anim_id = movement.actions()->anim_for(e.anim_set, e.action);
}

// The goal record's ctor + push, then the starter's vt+0x80. The word's facing is
// the STARTER's (0x4E0C90 writes esi's facing into every follower's record too,
// @0x4E1124). The stamina is full: 0x5DE3B0 sets it, and phase 7 does for the first
// arriver; the capture reads 15 on both sides at every first pick.
void OrderSystem::bout_push(std::size_t i, std::uint32_t opp1, int word_facing,
                            MovementSystem& movement, IRng& rng) {
    auto& all = world_.store->all_mutable();
    if (i >= all.size() || bout_of(i)) return;
    Entity& e = all[i];
    BoutRecord r;
    r.self = static_cast<std::uint32_t>(i);
    r.opp1 = opp1;
    r.phase = 7;
    r.word = with_facing(kStaminaMask, word_facing);
    // Retail leaves the fighting set on him until a later writer (not read); the
    // recode puts back the one he had when the goal pops.
    r.prior_anim_set = e.anim_set;
    movement.cancel_goto(i);   // 0x407FD1: the stack clears under the new goal
    if (Slot* s = slot_for(i)) s->leg_active = false;
    movement.set_pinned(i, true);
    auto it = std::lower_bound(
        bouts_.begin(), bouts_.end(), r.self,
        [](const BoutRecord& a, std::uint32_t k) { return a.self < k; });
    bouts_.insert(it, r);
    bout_refresh(i, movement, rng);
}

// The goal's pop: the mover has him back, the order underneath resumes.
void OrderSystem::bout_erase(std::size_t i, MovementSystem& movement) {
    BoutRecord* r = bout_of(i);
    if (!r) return;
    auto& all = world_.store->all_mutable();
    if (i < all.size()) all[i].anim_set = r->prior_anim_set;
    movement.set_pinned(i, false);
    bouts_.erase(bouts_.begin() + (r - bouts_.data()));
}

bool OrderSystem::end_bout_at_reset(std::size_t i, MovementSystem& movement) {
    if (!bout_of(i)) return false;
    bout_erase(i, movement);
    auto& all = world_.store->all_mutable();
    if (i >= all.size()) return true;
    Entity& e = all[i];
    e.action = 2;
    e.frame = 0;
    if (movement.actions()) e.anim_id = movement.actions()->anim_for(e.anim_set, 2);
    return true;
}

// A person whose goal pops with no notify 19 (re-target failed, the opponent gone,
// the cap). Retail refreshes him after the pop (vt+0x80, one draw), and on the
// re-target path before it too, where 0x5D7110 case 0xD stands him (action 2,
// frame 0): there is no get-up row on this path. The capture's one sample still
// read action 23 frame 9 at his next order exec two ticks later, which that reading
// does not explain. The recode has no later goal refresh, so he stands
// here on every path.
void OrderSystem::bout_pop(std::size_t i, MovementSystem& movement, IRng& rng) {
    if (!bout_of(i)) return;
    auto& all = world_.store->all_mutable();
    bout_erase(i, movement);
    (void)rng.next_u32();   // 0x296, the refresh after the pop
    if (i >= all.size()) return;
    Entity& e = all[i];
    e.action = 2;
    e.frame = 0;
    if (movement.actions()) e.anim_id = movement.actions()->anim_for(e.anim_set, 2);
}

// vt+0xB8 0x5DE580: the beaten person's reaction to the goal's end. Bits 0 read
// the action; 1 = knees (action 20, Stop for frames + 32 + rng(0x2C8)&0x1F), 2 =
// down (action 19, frames + 64 + rng(0x2C9)&0x3F); then both bits set, so a
// second call does nothing.
void OrderSystem::bout_beaten_react(std::size_t i, MovementSystem& movement, IRng& rng) {
    auto& all = world_.store->all_mutable();
    if (i >= all.size()) return;
    Entity& e = all[i];
    if (e.beaten == 0) {
        const int a = e.action;
        if (a == 20 || a == 17 || a == 21) e.beaten = 1;
        else if (a == 19 || a == 22 || a == 23 || a == 28 || a == 18) e.beaten = 2;
    }
    if (e.beaten != 1 && e.beaten != 2) return;
    const BoutTables t = bout_tables(movement);
    const bool knees = e.beaten == 1;
    e.action = knees ? 20 : 19;
    if (t.actions) e.anim_id = t.actions->anim_for(e.anim_set, e.action);
    const int frames = bout_anim_frames(t, e.anim_id, e.facing);
    const int wait = knees ? static_cast<int>(rng.next_u32() & 0x1Fu) + frames + 32
                           : static_cast<int>(rng.next_u32() & 0x3Fu) + frames + 64;
    (void)rng.next_u32();   // 0x296: its own vt+0x80, after the Stop is pushed
    e.frame = 0;
    e.beaten = 3;
    BoutRecord r;
    r.self = static_cast<std::uint32_t>(i);
    r.phase = kBoutRecover;
    // The record keeps the wait in goal 13's trigger byte. Retail's Stop goal
    // holds a wider count (a guard's is 12000), so a long get-up row would not
    // wrap there; the stock bank's longest asks for 143 (set 0's action 19, 16
    // frames + 64 + 63), and anything past the byte is held at 255.
    r.trigger = static_cast<std::uint8_t>(std::min(wait, 255));
    r.cart_row = 1;   // the Stop goal holds the order
    if (const BoutRecord* old = bout_of(i)) {
        r.prior_anim_set = old->prior_anim_set;
        bouts_.erase(bouts_.begin() + (old - bouts_.data()));
    } else {
        r.prior_anim_set = e.anim_set;
    }
    movement.set_pinned(i, true);
    auto it = std::lower_bound(
        bouts_.begin(), bouts_.end(), r.self,
        [](const BoutRecord& a, std::uint32_t k) { return a.self < k; });
    bouts_.insert(it, r);
}

// Notify 13 (0x5D6B70): the attacker tells the defender what is coming.
void OrderSystem::bout_notify13(std::size_t rx, std::size_t tx) {
    BoutRecord* r = bout_of(rx);
    const BoutRecord* a = bout_of(tx);
    if (!r || !a || r->phase == kBoutRecover || !r->top_is_13()) return;
    r->opp1 = static_cast<std::uint32_t>(tx) + 1;
    r->phase = 3;
    r->move = a->move;
    r->trigger = a->trigger;
    r->cart_row = a->cart_row;
    const std::uint32_t mask = kHit | kFront | kMissTurns | kBit2;
    r->word = (r->word & ~mask) | (a->word & mask);
}

// Notify 19: the bout is over for rx. His walk goals pop, his outcome goes into
// p+0x64 bits 20-21, the goal pops, then vt+0xB8.
void OrderSystem::bout_notify19(std::size_t rx, MovementSystem& movement, IRng& rng) {
    auto& all = world_.store->all_mutable();
    if (rx >= all.size() || !fighter_valid(all, static_cast<std::uint32_t>(rx) + 1)) return;
    BoutRecord* r = bout_of(rx);
    if (!r || r->phase == kBoutRecover) return;
    Entity& e = all[rx];
    e.beaten = static_cast<std::uint8_t>(outcome(r->word));
    bout_erase(rx, movement);
    bout_beaten_react(rx, movement, rng);
    // The handler's own vt+0x80 comes last (05D/005D6B70.txt L101), with the Stop on
    // top: 0x5D7110 case 1 stands him. So the get-up row 0x5DE580 wrote is never
    // shown on this path: he is on his feet at once and holds still for the Stop.
    (void)rng.next_u32();   // 0x296
    e.action = 2;
    e.frame = 0;
    if (movement.actions()) e.anim_id = movement.actions()->anim_for(e.anim_set, 2);
}

// The attacker's own end of the goal (phase 2 and phase 5): his bits, his pop.
void OrderSystem::bout_self_end(std::size_t i, MovementSystem& movement, IRng& rng) {
    BoutRecord* r = bout_of(i);
    if (!r) return;
    auto& all = world_.store->all_mutable();
    all[i].beaten = static_cast<std::uint8_t>(outcome(r->word));
    bout_pop(i, movement, rng);
}

// 0x466240: the sidestep the applier asked for, a walk goal on top of goal 13.
// Against a standing opponent a +-10 px step square to the word's facing;
// against a downed one the walk to where his body lies. (The retail L-shaped walk
// and the walk back when the goal later pops are reduced to the outward offset:
// the ending this produces reads the same)
void OrderSystem::bout_sidestep(BoutRecord& r, IRng& rng) {
    r.word &= ~kSidestep;
    const BoutRecord* o = r.opp1 ? bout_of(r.opp1 - 1) : nullptr;
    if (!o || o->phase == kBoutRecover || !o->top_is_13()) return;
    const int out = outcome(o->word);
    if (out <= 1) {
        const int side = (rng.next_u32() & 1u) != 0 ? 1 : -1;   // 0x16E
        unsigned v11 = (static_cast<unsigned>(facing(r.word)) + static_cast<unsigned>(side)) & 0xFFu;
        if (v11 > 7u) v11 -= 8u;
        switch (v11 >> 1) {
            case 0: r.step_x = -10; break;
            case 1: r.step_y = -10; break;
            case 2: r.step_x = 10; break;
            case 3: r.step_y = 10; break;
            default: break;
        }
    } else if (out == 2) {
        int vx = 0, vy = 0;
        switch (facing(o->word)) {
            case 0: vx = -1; vy = 1; break;
            case 1: vx = -1; break;
            case 2: vx = -1; vy = -1; break;
            case 3: vy = -1; break;
            case 4: vx = 1; vy = -1; break;
            case 5: vx = 1; break;
            case 6: vx = 1; vy = 1; break;
            case 7: vy = 1; break;
            default: break;
        }
        if (vx != 0 && vy != 0) {
            r.step_x = static_cast<std::int16_t>(19 * vx);
            r.step_y = static_cast<std::int16_t>(19 * vy);
        } else if (vx != 0) {
            (void)rng.next_u32();   // 0x16F (the value is unused)
            r.step_x = static_cast<std::int16_t>(27 * vx);
        } else {
            (void)rng.next_u32();   // 0x170
            r.step_y = static_cast<std::int16_t>(27 * vy);
        }
    } else {
        return;
    }
    (void)rng.next_u32();   // 0x296: the walk's vt+0x80 (@0x46652D)
    r.phase = 0;
}

// 0x4E1260, called on the fighter's LEADER (+0xBC, `mov ecx, [edi+0BCh]` @0x6F6080):
// whoever the leader, or else one of the leader's men, is fighting names the other
// side; that side's head, or one of the head's men, whose top goal 13 has no
// opponent yet is the answer. A man with no leader asks the null person
// dword_79C628, who fights nobody: 0.
std::uint32_t OrderSystem::bout_retarget(std::uint32_t leader1) const {
    const auto& all = world_.store->all();
    if (leader1 == 0 || leader1 > all.size()) return 0;
    const auto enemy_of = [&](std::size_t i) -> std::uint32_t {
        if (!in_close_combat(i)) return 0;
        const std::uint32_t o = bout_of(i)->opp1;
        return fighter_valid(all, o) ? o : 0;
    };
    std::uint32_t v2 = enemy_of(leader1 - 1);
    if (v2 == 0)
        for (std::uint32_t f : all[leader1 - 1].squad) {
            if (f == 0 || f > all.size()) continue;
            v2 = enemy_of(f - 1);
            if (v2 != 0) break;
        }
    if (v2 == 0) return 0;
    const std::uint32_t head = bout_head_of(v2);
    if (head == 0 || !fighter_valid(all, head) || !in_close_combat(head - 1)) return 0;
    if (bout_of(head - 1)->opp1 == 0) return head;
    for (std::uint32_t f : all[head - 1].squad)
        if (f != 0 && f <= all.size() && in_close_combat(f - 1) && bout_of(f - 1)->opp1 == 0)
            return f;
    return 0;
}

// 0x4E02E0 (thunk 0x40255E): is `self`'s side a match for `other`'s? Mine is my
// followers + 1; his by class: a head (28 / 31) his followers + 1, a 29 his leader's
// followers + 1 (1 with no leader), police and F.B.I. their squad object's count
// (not modelled: 1), anyone else passes. With my order's flag bit 1 clear his must
// not exceed mine; set, 2 * mine >= his when I hold a gun, else 3 * mine >= 2 * his.
bool OrderSystem::bout_side_matches(std::size_t self, std::size_t other) const {
    const auto& all = world_.store->all();
    const Entity& me = all[self];
    const Entity& him = all[other];
    const int v2 = static_cast<int>(me.squad.size()) + 1;
    int v5 = 1;
    switch (him.raw_tag) {
        case 17: case 18: case 19: case 20:
            break;
        case 28: case 31:
            v5 = static_cast<int>(him.squad.size()) + 1;
            break;
        case 29:
            if (him.squad_leader1 != 0 && him.squad_leader1 <= all.size())
                v5 = static_cast<int>(all[him.squad_leader1 - 1].squad.size()) + 1;
            break;
        default:
            return true;
    }
    const Slot* s = slot_for(self);
    const Order* o = s ? s->q.current() : nullptr;
    if (!o || (o->flags & kOrderAggressive) == 0) return v5 <= v2;
    const bool gun = me.weapon == 1 || me.weapon == 2 || me.weapon == 3 || me.weapon == 9 ||
                     me.weapon == 10;
    return gun ? 2 * v2 >= v5 : 3 * v2 >= 2 * v5;
}

// Who answers for this person in a brawl (Assault L530-540): a boss (28) himself,
// a 29 his +0xBC, a 31 himself when he is his own +0xC0 head, else his +0xBC.
std::uint32_t OrderSystem::bout_head_of(std::uint32_t index1) const {
    const auto& all = world_.store->all();
    if (index1 == 0 || index1 > all.size()) return 0;
    const Entity& t = all[index1 - 1];
    switch (t.raw_tag) {
        case 28: return index1;
        case 29: return t.squad_leader1;
        case 31: return crew_head_of(all, index1) == index1 ? index1 : t.squad_leader1;
        default: return 0;
    }
}

// 0x4E0C90: `self` and his followers each take the nearest of head + his
// followers (0x6F9AD0 compares 0x40923C distances), taking him off the list. An
// opponent already fighting someone else leaves the record with no opponent, for
// re-target. Out of opponents: no opponent, phase 7.
void OrderSystem::bout_brawl(std::size_t self, std::uint32_t head1, MovementSystem& movement,
                             IRng& rng) {
    auto& all = world_.store->all_mutable();
    if (head1 == 0 || head1 > all.size()) return;
    std::vector<std::uint32_t> list;
    list.push_back(head1);
    for (std::uint32_t f : all[head1 - 1].squad)
        if (fighter_valid(all, f)) list.push_back(f);
    const int esi_facing = all[self].facing;
    const std::uint32_t self1 = static_cast<std::uint32_t>(self) + 1;
    const auto take_nearest = [&](std::size_t me) -> std::uint32_t {
        if (list.empty()) return 0;
        const Entity& p = all[me];
        std::size_t best = 0;
        int best_d = -1;
        for (std::size_t k = 0; k < list.size(); ++k) {
            const Entity& c = all[list[k] - 1];
            const int dx = 96 * (c.fine_col - p.fine_col) + c.sub_x - p.sub_x;
            const int dy = 96 * (c.fine_row - p.fine_row) + c.sub_y - p.sub_y;
            const int d = dx * dx + dy * dy;
            if (best_d < 0 || d < best_d) {
                best_d = d;
                best = k;
            }
        }
        const std::uint32_t got = list[best];
        list.erase(list.begin() + static_cast<std::ptrdiff_t>(best));
        return got;
    };
    const auto opp_for = [&](std::uint32_t partner, std::uint32_t me1) -> std::uint32_t {
        if (partner != 0 && in_close_combat(partner - 1) && bout_of(partner - 1)->opp1 != me1)
            return 0;
        return partner;
    };
    if (!in_close_combat(self)) {
        bout_erase(self, movement);   // a get-up in progress
        bout_push(self, opp_for(take_nearest(self), self1), esi_facing, movement, rng);
    }
    const std::vector<std::uint32_t> followers = all[self].squad;
    for (std::uint32_t f : followers) {
        if (!fighter_valid(all, f) || in_close_combat(f - 1)) continue;
        bout_erase(f - 1, movement);
        bout_push(f - 1, opp_for(take_nearest(f - 1), f), esi_facing, movement, rng);
    }
}

// target.vt+0xA8(attacker): 0 no fight now, 1 fight, 2 he shoots.
// Gang persons (28/29/31): 0x4E0620. Everyone else: 0x5DE3B0, always 1.
// Not modelled, documented the +0x18/+0x1C per-gang attitude bytes
// behind 0x408D64 (> 0x80 adds 1; both bytes 0 reads 128, so it adds nothing).
int OrderSystem::bout_target_reacts(std::size_t target, std::size_t attacker,
                                    MovementSystem& movement, IRng& rng) {
    auto& all = world_.store->all_mutable();
    Entity& t = all[target];
    const Entity& a = all[attacker];
    const std::uint32_t a1 = static_cast<std::uint32_t>(attacker) + 1;
    if (!hood_class(t, static_cast<std::uint32_t>(target) + 1, world_.gang_command)) {
        if (!in_close_combat(target)) bout_push(target, a1, t.facing, movement, rng);
        return 1;
    }
    const Slot* ts = slot_for(target);
    const Order* to = ts ? ts->q.current() : nullptr;
    const auto shoot_back = [&] {
        engage(target, a1, a.id);
        return 2;
    };
    // vt+0xB4 0x5DE530: already on a Shoot goal.
    if (to && to->kind == OrderKind::Shoot) return shoot_back();
    if (in_close_combat(target)) return 1;   // vt+0xB0
    int v2 = 0;
    if (to) {
        const int kind = static_cast<int>(to->kind);
        v2 = (kind == 0 || kind == 14) ? 2 : 1;
        if ((to->flags & kOrderAggressive) != 0) --v2;
    }
    if (t.intelligence > 0x20) --v2;
    // `(unsigned __int8)v2 > 3` clamps, and a negative wraps there too.
    int u = v2 & 0xFF;
    if (u > 3) u = 3;
    const int odds = (u - static_cast<int>(a.squad.size()) +
                      static_cast<int>(t.squad.size() & 0xFF)) & 0xFF;
    const bool armed = t.weapon == 1 || t.weapon == 2 || t.weapon == 3 ||
                       t.weapon == 9 || t.weapon == 10;
    const auto wants_to_shoot = [&] {
        if (!armed) return false;
        int stance = 4;
        if (world_.gangs && t.gang >= 0 && a.gang >= 0 &&
            static_cast<std::size_t>(t.gang) < world_.gangs->size() && a.gang < 4)
            stance = (*world_.gangs)[static_cast<std::size_t>(t.gang)]
                         .stance[static_cast<std::size_t>(a.gang)];
        return stance >= 3 || t.intelligence < 0x10;
    };
    if (odds < 3) {
        // 0x4E0620 refuses at 48 px on either axis: the attacker's walk goal ended
        // by a target who has since moved on. The recode's contact is the chase's
        // one cell (the goal's approach closes the rest), so a stale arrival is a
        // target past that cell.
        if (std::abs(a.fine_col - t.fine_col) > 1 || std::abs(a.fine_row - t.fine_row) > 1) {
            movement.cancel_goto(target);   // vt+0xAC: he stands
            return 0;
        }
    }
    if (wants_to_shoot()) return shoot_back();
    bout_brawl(target, a1, movement, rng);
    return 1;
}

// One goal-13 person update: 0x6F22D0 case 0xD then 0x5D2740 case 0xD.
void OrderSystem::bout_update(std::size_t i, MovementSystem& movement, IRng& rng) {
    auto& all = world_.store->all_mutable();
    if (!fighter_valid(all, static_cast<std::uint32_t>(i) + 1)) {
        // Dead, arrested or vanished: his goal stack goes with him, and the
        // opponent's next mirror check reads it.
        bout_erase(i, movement);
        return;
    }
    BoutRecord* rp = bout_of(i);
    if (!rp) return;
    Entity& e = all[i];
    movement.set_pinned(i, true);
    const int speed = tick_scale_;
    const BoutTables t = bout_tables(movement);
    const auto frames_now = [&] { return bout_anim_frames(t, e.anim_id, e.facing); };
    const auto advance_clamped = [&] {
        const int f = e.frame + speed;
        const int n = frames_now();
        e.frame = static_cast<std::uint8_t>(f >= n ? n - 1 : f);
    };

    if (rp->phase == kBoutRecover) {
        // The Stop goal: hold the get-up row, frame clamped, then stand.
        advance_clamped();
        if (rp->trigger > speed) {
            rp->trigger = static_cast<std::uint8_t>(rp->trigger - speed);
            return;
        }
        bout_erase(i, movement);
        e.action = 2;
        e.frame = 0;
        if (t.actions) e.anim_id = t.actions->anim_for(e.anim_set, 2);
        return;
    }
    if (!rp->top_is_13()) {
        // The walk goal 0x466240 pushed. Action 0 as captured (a0 f10, f11, f0).
        const int sx = std::clamp<int>(rp->step_x, -kBoutStride, kBoutStride);
        const int sy = std::clamp<int>(rp->step_y, -kBoutStride, kBoutStride);
        // A step the street does not allow ends the walk where he stands.
        const bool went = bout_step(e, sx, sy, movement);
        rp->step_x = went ? static_cast<std::int16_t>(rp->step_x - sx) : std::int16_t{0};
        rp->step_y = went ? static_cast<std::int16_t>(rp->step_y - sy) : std::int16_t{0};
        if (rp->top_is_13()) {
            e.action = 2;
            e.frame = 0;
            if (t.actions) e.anim_id = t.actions->anim_for(e.anim_set, 2);
        } else {
            e.action = 0;
            if (t.actions) e.anim_id = t.actions->anim_for(e.anim_set, 0);
            e.frame = static_cast<std::uint8_t>((e.frame + speed) % frames_now());
        }
        return;
    }
    if (++rp->age >= kBoutUpdateCap) {
        ++bout_cap_hits_;
        bout_pop(i, movement, rng);
        return;
    }

    // The hood arm: the event frame (+0xC5), and phase 7 with nobody re-targets.
    const bool hood = hood_class(e, static_cast<std::uint32_t>(i) + 1, world_.gang_command);
    const std::uint16_t cue_key = static_cast<std::uint16_t>((e.action << 8) | e.frame);
    if (bout_event_frame(e.anim_set, e.action, e.frame) && rp->cued != cue_key) {
        rp->cued = cue_key;
        if (e.raw_tag >= 28 && e.raw_tag <= 31) {
            // 0x6A89D0's rows for classes 0x1C..0x1F. Other actions at an event
            // frame count +0xC5 but no row plays for them.
            if (e.action == 12) push_combat_cue(CombatSoundCue::kAnimKick, e, i, false);
            else if (e.action == 14) push_combat_cue(CombatSoundCue::kAnimCoup, e, i, false);
            else if (e.action == 15 || e.action == 16)
                push_combat_cue(CombatSoundCue::kAnimStrike, e, i, false);
        }
    }
    if (rp->phase == 7 && rp->opp1 == 0) {
        if (hood && e.gang >= 0) {
            // 0x6F6074-0x6F60C9: the re-target is asked of his LEADER (+0xBC), then
            // vt+0x80; with nobody found and the leader not in goal 13 himself the
            // goal pops and he is refreshed again.
            const std::uint32_t leader = e.squad_leader1;
            const std::uint32_t found = bout_retarget(leader);
            rp->opp1 = found;
            bout_refresh(i, movement, rng);
            if (found == 0 &&
                !(leader != 0 && leader <= all.size() && in_close_combat(leader - 1))) {
                bout_pop(i, movement, rng);
                return;
            }
        } else if (e.raw_tag == 16) {
            // 0x5D2740 L3548-3555: the civilian pops, vt+0x80, then vt+0xB8, which
            // gets him up from the row he was left in.
            bout_erase(i, movement);
            (void)rng.next_u32();   // 0x296
            bout_beaten_react(i, movement, rng);
            if (bout_of(i) == nullptr) {   // he was on his feet: the recode stands him
                e.action = 2;
                e.frame = 0;
                if (t.actions) e.anim_id = t.actions->anim_for(e.anim_set, 2);
            }
            return;
        } else {
            // Retail's gang-15 hoods skip the arm and the other classes have none:
            // they would stand in phase 7 for ever. Simple choice: they pop.
            bout_pop(i, movement, rng);
            return;
        }
    }

    // The base arm's mirror check.
    BoutRecord* op = nullptr;
    if (rp->opp1 != 0) {
        if (rp->opp1 > all.size() || !fighter_valid(all, rp->opp1)) {
            bout_pop(i, movement, rng);   // LABEL_706
            return;
        }
        op = bout_of(rp->opp1 - 1);
        if (!op || op->phase == kBoutRecover || !op->top_is_13() ||
            op->opp1 != static_cast<std::uint32_t>(i) + 1) {
            rp->opp1 = 0;
            rp->phase = 7;
            return;
        }
    } else {
        rp->phase = 7;
    }
    const std::size_t oi = rp->opp1 ? rp->opp1 - 1 : 0;
    // Recode only: "moved mid-fight". Retail's goal owns the fighter's position, but
    // here a walk re-plan can still hop a man off a built cell (movement.cpp), and
    // at 0x465150's range band 1 fists never land, so the pair would trade misses to
    // the cap. Simple choice: a pair a cell or more apart walks in again.
    if (op && rp->phase != 7) {
        const Entity& far = all[oi];
        if (range_cells(e.fine_col, e.fine_row, e.sub_x, e.sub_y, far.fine_col, far.fine_row,
                        far.sub_x, far.sub_y) >= 1) {
            rp->phase = 7;
            op->phase = 7;
        }
    }

    switch (rp->phase) {
        case 0: {
            rp->phase = 1;
            // The early branch ends in the attacker's vt+0x80 (@0x465473).
            if (!bout_pick(t, e, all[oi], *rp, *op, rng,
                           is_gang_command(all[oi], static_cast<std::uint32_t>(oi) + 1,
                                           world_.gang_command)))
                bout_refresh(i, movement, rng);
            bout_notify13(oi, i);
            e.frame = 0;
            return;
        }
        case 1:
            if (rp->trigger > speed) {
                rp->trigger = static_cast<std::uint8_t>(rp->trigger - speed);
                advance_clamped();
                return;
            }
            rp->trigger = 0;
            rp->phase = 2;
            // Notify 17: the defender reacts, and the attacker's wait becomes the
            // length of that reaction.
            op->phase = 4;
            bout_apply(t, all[oi], *op, rp, rng);
            rp->trigger = op->trigger;
            [[fallthrough]];
        case 2: {
            const int f = e.frame + speed;
            const int n = frames_now();
            if (n > f) {
                e.frame = static_cast<std::uint8_t>(f);
                rp->trigger = static_cast<std::uint8_t>(rp->trigger <= speed ? 0 : rp->trigger - speed);
                return;
            }
            e.frame = static_cast<std::uint8_t>(n - 1);
            if (rp->trigger > speed) {
                rp->trigger = static_cast<std::uint8_t>(rp->trigger - speed);
                return;
            }
            const std::uint32_t w = rp->word;
            const int oclass = all[oi].raw_tag;
            if ((w & kMissTurns) != 0) {
                if (stamina(w) == 0) {
                    bout_notify19(oi, movement, rng);
                    bout_beaten_react(oi, movement, rng);
                    bout_self_end(i, movement, rng);
                    return;
                }
                rp->phase = 0;
                if ((w & kSidestep) != 0) bout_sidestep(*rp, rng);
                return;
            }
            if (oclass != 16 && oclass != 15) {
                rp->phase = 3;
                if (op->top_is_13()) op->phase = 0;   // notify 18
                e.frame = 0;
                return;
            }
            if ((w & kHit) == 0) {
                // A civilian the blow missed runs (vt+0xF8), and the bout is over.
                bout_notify19(oi, movement, rng);
                flee_requests_.emplace_back(oi, i);
                bout_self_end(i, movement, rng);
                return;
            }
            rp->phase = 0;
            if ((w & kSidestep) != 0) bout_sidestep(*rp, rng);
            return;
        }
        case 4: {
            const int f = e.frame + speed;
            e.frame = static_cast<std::uint8_t>(f);
            if (frames_now() > f) return;
            rp->phase = 5;
            const int out = outcome(rp->word);
            if (out == 0 || out == 1) {
                rp->word = with_facing(rp->word, e.facing);
                e.action = out == 0 ? 2 : 45;
            }
            if (t.actions) e.anim_id = t.actions->anim_for(e.anim_set, e.action);
            e.frame = static_cast<std::uint8_t>(frames_now() - 1);
            return;
        }
        case 5:
            if (stamina(rp->word) != 0) return;
            bout_notify19(oi, movement, rng);
            bout_self_end(i, movement, rng);
            return;
        case 7: {
            const int n = frames_now();
            const int f = e.frame + speed;
            e.frame = static_cast<std::uint8_t>(n <= f ? f % n : f);
            if (rp->opp1 == 0) return;
            Entity& o = all[oi];
            const int dx = 96 * (o.fine_col - e.fine_col) + o.sub_x - e.sub_x;
            const int dy = 96 * (o.fine_row - e.fine_row) + o.sub_y - e.sub_y;
            const int ax = std::abs(dx), ay = std::abs(dy);
            if (ax > kBoutReach || ay > kBoutReach) {
                // L3567-3590: the heading to him (0x4056BE -> 0x60A970, 0..255) and
                // 4 px along it (0x4089C2 / 0x403B98 -> 0x60AC10 / 0x60AC50). The
                // test after it compares the SIGNED step with the distance left on
                // each axis and, when the step is the larger, puts him 10 px off on
                // both; at 4 px and a reach of 10 no heading passes it (a step of
                // 1 px or more on an axis needs more than 1 px left there), so the
                // arm is kept as read and does not run. The step was the sign of
                // each axis times 4 before, with the test on its absolute value:
                // a pair 96 px apart with 2 px across jumped 86 px in one update.
                const std::uint8_t h = FireSystem::heading_to(dx, dy);
                const int vx = FireSystem::mul_sin(h, kBoutStride);
                const int vy = FireSystem::mul_cos(h, kBoutStride);
                int sx = vx, sy = vy;
                if (vx > ax || vy > ay) {
                    sx = vx <= 0 ? kBoutReach - ax : ax - kBoutReach;
                    sy = vy <= 0 ? kBoutReach - ay : ay - kBoutReach;
                }
                // Refused by the street: the longer axis alone, then the other.
                if (!bout_step(e, sx, sy, movement)) {
                    const bool x_first = ax >= ay;
                    if (!bout_step(e, x_first ? sx : 0, x_first ? 0 : sy, movement) ||
                        (x_first ? sx : sy) == 0)
                        (void)bout_step(e, x_first ? 0 : sx, x_first ? sy : 0, movement);
                }
                return;
            }
            // Arrived (L3606-3625). A civilian (16) waits and the other picks first.
            // Each turns to the other and is refreshed (vt+0x80): they stand.
            const int ow = 96 * o.fine_col + o.sub_x, oh = 96 * o.fine_row + o.sub_y;
            const int mw = 96 * e.fine_col + e.sub_x, mh = 96 * e.fine_row + e.sub_y;
            rp->phase = e.raw_tag == 16 ? 6 : 0;
            bout_face_point(e, *rp, ow, oh);
            bout_refresh(i, movement, rng);
            op->phase = e.raw_tag == 16 ? 0 : 6;
            bout_face_point(o, *op, mw, mh);
            bout_refresh(oi, movement, rng);
            // Quirk kept: his word takes MY facing (`*(v417+8)` is me, L3621); the
            // capture has both words at fc5 at the first pick.
            op->word = with_facing(op->word, e.facing);
            rp->word |= kStaminaMask;
            e.frame = 0;
            return;
        }
        case 8:
            e.frame = 0;
            rp->phase = 1;
            return;
        default:   // 3, 6: waiting for the other side
            return;
    }
}

void OrderSystem::debug_stage_bout(std::size_t att, std::size_t def, std::uint32_t def_word,
                                   MovementSystem& movement, IRng& rng) {
    if (!world_.store) return;
    auto& all = world_.store->all_mutable();
    if (att >= all.size() || def >= all.size() || att == def) return;
    bout_erase(att, movement);
    bout_erase(def, movement);
    Entity& a = all[att];
    Entity& d = all[def];
    // In contact: the defender 10 px east of the attacker (phase 7's reach).
    d.fine_col = a.fine_col;
    d.fine_row = a.fine_row;
    d.sub_x = a.sub_x;
    d.sub_y = a.sub_y;
    bout_add_px(d, kBoutReach, 0);
    bout_push(att, static_cast<std::uint32_t>(def) + 1, a.facing, movement, rng);
    bout_push(def, static_cast<std::uint32_t>(att) + 1, a.facing, movement, rng);
    BoutRecord* ra = bout_of(att);
    BoutRecord* rd = bout_of(def);
    bout_face_point(a, *ra, 96 * d.fine_col + d.sub_x, 96 * d.fine_row + d.sub_y);
    bout_face_point(d, *rd, 96 * a.fine_col + a.sub_x, 96 * a.fine_row + a.sub_y);
    ra->phase = 0;
    rd->phase = 6;
    ra->word = with_facing(kStaminaMask, a.facing);
    rd->word = with_facing(def_word, d.facing);
    const BoutTables t = bout_tables(movement);
    a.action = 2;
    a.frame = 0;
    d.action = outcome(def_word) == 2 ? 23 : outcome(def_word) == 1 ? 45 : 2;
    if (t.actions) {
        a.anim_id = t.actions->anim_for(a.anim_set, a.action);
        d.anim_id = t.actions->anim_for(d.anim_set, d.action);
    }
    d.frame = static_cast<std::uint8_t>(bout_anim_frames(t, d.anim_id, d.facing) - 1);
}
void OrderSystem::tick_bouts(MovementSystem& movement, IRng& rng) {
    if (bouts_.empty() || !world_.store) return;
    bout_order_scratch_.clear();
    for (const BoutRecord& r : bouts_) bout_order_scratch_.push_back(r.self);
    for (std::uint32_t i : bout_order_scratch_)
        if (bout_of(i)) bout_update(i, movement, rng);
}

}  // namespace goc::core
