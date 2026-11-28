#include "core/combat/bout.h"

#include <cstdlib>

#include "core/combat/combat.h"

namespace goc::core {
namespace {

using namespace bout_word;

// The recode's CartAttackType::sections are in FILE order (loader 0x464A80):
// +0/+4 non-hit behind, +2/+12 hit behind, +1/+8 non-hit front, +3/+16 hit front.
enum Section : std::size_t {
    kNonHitBehind = 0,
    kHitBehind = 1,
    kNonHitFront = 2,
    kHitFront = 3,
};

// rows[rng % n]. Retail divides by the count byte, so an empty section would
// fault there; stock data has none (pinned by test_bout). No draw when empty.
const data::CartRow* draw_row(const data::CartTable& cart, int move, Section sec,
                              IRng& rng, std::uint8_t& index) {
    const auto& rows = cart.type(static_cast<std::size_t>(move)).sections[sec];
    if (rows.empty()) return nullptr;
    index = static_cast<std::uint8_t>(rng.next_u32() %
                                      static_cast<std::uint32_t>(rows.size()));
    return &rows[index];
}

// The 8-way step tables at 0x46555B / 0x4655D0 and 0x466240's second switch.
void octant_step(int facing, int& dx, int& dy) {
    switch (facing) {
        case 0: dx = -1; dy = 1; break;
        case 1: dx = -1; dy = 0; break;
        case 2: dx = -1; dy = -1; break;
        case 3: dx = 0; dy = -1; break;
        case 4: dx = 1; dy = -1; break;
        case 5: dx = 1; dy = 0; break;
        case 6: dx = 1; dy = 1; break;
        case 7: dx = 0; dy = 1; break;
        default: dx = 0; dy = 0; break;
    }
}

// The move switch of 0x465330 (animSet x stance). Draws are retail's: stance 2
// and 3 draw before the coup test, 0x15C / 0x15E only when the coup fails.
std::uint8_t select_move(int anim_set, int stance, bool coup, IRng& rng) {
    const auto bit = [&rng] { return (rng.next_u32() & 1u) != 0; };
    switch (anim_set) {
        case 0:
            switch (stance) {
                case 0: return bit() ? 2 : 1;               // 0x15F
                case 1: return 5;
                case 2: return (bit() && coup) ? 12 : 9;    // 0x15F
                case 3: return (bit() && coup) ? 15 : 14;   // 0x161
                default: return 0;
            }
        case 4:
        case 5:
            switch (stance) {
                case 0: return bit() ? 3 : 0;               // 0x15A
                case 1: return 6;
                case 2:
                    switch (rng.next_u32() % 3u) {          // 0x15B
                        case 0: return 8;
                        case 1: return 10;
                        default:
                            if (coup) return 12;
                            return bit() ? 8 : 10;          // 0x15C
                    }
                case 3:
                    switch (rng.next_u32() % 3u) {          // 0x15D
                        case 0: return 13;
                        case 1:
                            if (coup) return 15;
                            return bit() ? 13 : 14;         // 0x15E
                        default: return 14;
                    }
                default: return 0;
            }
        case 0xB:
            switch (stance) {
                case 0: return 4;
                case 1: return 7;
                case 2: return (bit() && coup) ? 12 : 11;   // 0x162
                case 3: return (bit() && coup) ? 15 : 14;   // 0x163
                default: return 0;
            }
        default:
            return 0;   // v48's initial value: other sets take move 0 unread
    }
}

std::uint8_t move_action(std::uint8_t move) {
    switch (move) {
        case 0: case 8: case 13: return 7;
        case 1: return 11;
        case 2: case 4: return 15;
        case 3: return 8;
        case 5: case 7: case 9: case 11: return 16;
        case 6: case 10: return 9;
        case 12: case 15: return 14;   // the coup
        case 14: return 12;            // the kick
        default: return 7;
    }
}

int abs_diff(int a, int b) { return a >= b ? a - b : b - a; }

std::uint8_t remap(const BoutTables& t, const Entity& e) {
    return t.actions ? t.actions->anim_for(e.anim_set, e.action) : e.anim_id;
}

// The facing rotation shared by results 3 and 4 (0x465C20): when the blow came
// from the opposed side (difference 3..5 and front) turn by 6 - diff. Eight
// facings is the person rows' count at +4 of the anim record.
void rotate_by_diff(Entity& d, BoutRecord& rec, int diff) {
    std::uint32_t& word = rec.word;
    if (diff < 3 || diff > 5 || (word & kFront) == 0) return;
    const int turn = 6 - diff;
    int f = d.facing + turn;
    int fl = rec.flip + turn;
    int wf = facing(word) + turn;
    if (f >= 8) f -= 8;
    if (fl >= 8) fl -= 8;
    if (wf >= 8) wf -= 8;
    d.facing = static_cast<std::uint8_t>(f);
    rec.flip = static_cast<std::uint8_t>(fl);
    word = with_facing(word, wf);
}

// Results 0xB and 0xC out of the spinning fall: swap +0x0E and +0x10, the word
// taking the flip value (0x465F..: a2[14] := a2[16], word := a2[16]).
void swap_facing_flip(Entity& d, BoutRecord& rec) {
    const std::uint8_t fl = rec.flip;
    rec.flip = d.facing;
    d.facing = fl;
    rec.word = with_facing(rec.word, fl);
}

}  // namespace

int bout_anim_frames(const BoutTables& t, int anim_row, int facing) {
    if (t.shapes && anim_row >= 0 &&
        static_cast<std::size_t>(anim_row) < t.shapes->size()) {
        const auto& row = (*t.shapes)[static_cast<std::size_t>(anim_row)];
        if (facing >= 0 && static_cast<std::size_t>(facing) < row.size() &&
            row[static_cast<std::size_t>(facing)].n_frames > 0)
            return row[static_cast<std::size_t>(facing)].n_frames;
    }
    return kBoutFallbackFrames;
}

void bout_add_px(Entity& e, int dx, int dy) {
    int x = 96 * static_cast<int>(e.fine_col) + e.sub_x + dx;
    int y = 96 * static_cast<int>(e.fine_row) + e.sub_y + dy;
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    e.fine_col = static_cast<std::uint16_t>(x / 96);
    e.fine_row = static_cast<std::uint16_t>(y / 96);
    e.sub_x = static_cast<std::int8_t>(x % 96);
    e.sub_y = static_cast<std::int8_t>(y % 96);
}

void bout_face_point(Entity& e, BoutRecord& rec, int world_x, int world_y) {
    int dx = world_x - (96 * static_cast<int>(e.fine_col) + e.sub_x);
    int dy = world_y - (96 * static_cast<int>(e.fine_row) + e.sub_y);
    const int ay = std::abs(dy);
    if (ay / 2 > std::abs(dx)) dx = 0;
    const int ax = std::abs(dx);
    if (ax / 2 > ay) dy = 0;
    e.facing = MovementSystem::facing_from_delta(dx, dy);
    rec.flip = MovementSystem::flip_from_delta(dx, dy);
}

bool bout_swing(const data::HitDamageTables& t, const Entity& attacker,
                const Entity& defender, IRng& rng, bool defender_command) {
    const auto sk = attacker.hood_skills();
    int atk = 1;
    switch (attacker.anim_set) {
        case 0: case 4: case 5: atk = (sk[1] >> 3) + 1; break;   // +0xAD Fists
        case 0xB: atk = (sk[8] >> 3) + 1; break;                 // +0xB4 Knives
        default: break;
    }
    int def = 0;
    // 0x465150's jumptable @0x4651D4: the command (class 30) is a default case.
    switch (defender_command ? 30 : defender.raw_tag) {
        case 17: case 19: def = (defender.police_stats[0] >> 5) + 1; break;
        case 28: case 29: case 31: def = (defender.stealth >> 3) + 1; break;
        default: def = static_cast<int>(rng.next_u32() & 3u) + 1; break;   // 0x155
    }
    int row = -1;
    switch (attacker.anim_set) {
        case 0: row = 4; break;
        case 1: row = 2; break;
        case 2: row = 3; break;
        case 3: row = 1; break;
        case 4: case 5: row = 5; break;
        case 9: case 10: row = 0; break;
        case 0xB: row = 6; break;
        default: break;
    }
    const int range = range_cells(attacker.fine_col, attacker.fine_row, attacker.sub_x,
                                  attacker.sub_y, defender.fine_col, defender.fine_row,
                                  defender.sub_x, defender.sub_y);
    const int base = row >= 0 ? t.hit(row, range) : 0;
    const int wobble = static_cast<int>(rng.next_u32() % 40u) + 80;    // 0x156
    const int chance = atk * wobble * base / (100 * def);
    return static_cast<int>(rng.next_u32() % 100u) + 1 < chance;       // 0x157
}

bool bout_event_frame(int anim_set, int action, int frame) {
    switch (anim_set) {
        case 0: case 11:
            if (action >= 15 && action <= 16 && frame == 4) return true;
            break;
        case 1: case 2:
            if (frame == 5) return true;
            break;
        case 3: case 9:
            if (frame == 1) return true;
            break;
        case 4: case 5:
            if (frame == 4) return true;
            break;
        case 6:
            if (frame == 7) return true;
            break;
        case 10:
            if (frame == 0 || frame == 3) return true;
            break;
        default:
            break;
    }
    if (action == 12) return frame == 4;
    return action == 14 && frame == 8;
}

bool bout_pick(const BoutTables& t, Entity& a, const Entity& opp, BoutRecord& rec,
               BoutRecord& opp_rec, IRng& rng, bool opp_command) {
    rec.word = with_facing(rec.word, a.facing);
    const int own_facing = a.facing & 0x1F;
    const int opp_world_x = 96 * static_cast<int>(opp.fine_col) + opp.sub_x;
    const int opp_world_y = 96 * static_cast<int>(opp.fine_row) + opp.sub_y;
    // The early branch 0x4653B0: an even facing and the opponent not down. v8 is
    // a u8: facing 0 with the -1 draw wraps to 247, so the switch matches no case
    // and the step is zero. +0x0E is read after the turn toward the opponent.
    // The 5 px are a WALK goal pushed on top of goal 13 (0x407068 is the router
    // 0x564060, @0x46546A), so the opponent's mirror check fails while he walks:
    // an even facing at a pick ends the pairing (the capture's last fight,
    // t2307518: one early pick, the other man's goal gone 6 ticks later).
    if ((own_facing & 1) == 0 && outcome(opp_rec.word) != 2) {
        const int side = (rng.next_u32() & 1u) != 0 ? 1 : -1;   // 0x168
        bout_face_point(a, rec, opp_world_x, opp_world_y);
        unsigned v8 = (static_cast<unsigned>(a.facing) + static_cast<unsigned>(side)) & 0xFFu;
        if (v8 > 7u) v8 -= 8u;
        int sx = 0, sy = 0;
        switch (v8 >> 1) {
            case 0: sx = -1; break;
            case 1: sy = -1; break;
            case 2: sx = 1; break;
            case 3: sy = 1; break;
            default: break;
        }
        rec.step_x = static_cast<std::int16_t>(5 * sx);
        rec.step_y = static_cast<std::int16_t>(5 * sy);
        rec.phase = 0;
        return false;
    }
    const bool hit = t.hit ? bout_swing(*t.hit, a, opp, rng, opp_command) : false;
    rec.word = hit ? (rec.word | kHit) : (rec.word & ~kHit);
    // The opponent's word takes his live facing only while he is up.
    if ((opp_rec.word & kOutcomeMask) == 0) opp_rec.word = with_facing(opp_rec.word, opp.facing);
    const int opp_facing = facing(opp_rec.word);
    const int v14 = abs_diff(opp_facing, own_facing);
    if (v14 >= 2 && v14 <= 6) {
        rec.word |= kFront;
    } else {
        // Face him; a downed one's body lies 19 px (action 23) or 27 px (22 /
        // 28) along his facing, so face that point.
        int fx = opp_world_x, fy = opp_world_y;
        if (outcome(opp_rec.word) == 2) {
            int dist = 0;
            if (opp.action == 23) dist = 19;
            else if (opp.action == 22 || opp.action == 28) dist = 27;
            int sx = 0, sy = 0;
            octant_step(opp_facing, sx, sy);
            fx += dist * sx;
            fy += dist * sy;
        }
        bout_face_point(a, rec, fx, fy);
        const int v19 = abs_diff(opp_facing, a.facing);
        rec.word = (v19 < 2 || v19 > 6) ? (rec.word & ~kFront) : (rec.word | kFront);
        rec.word = with_facing(rec.word, a.facing);
    }
    // Read once here (v21 @0x4656C9): the coup and the stance share this word.
    const std::uint32_t v21 = opp_rec.word;
    int stance = 0;
    switch (outcome(v21)) {
        case 0: stance = (rng.next_u32() & 1u) != 0 ? 1 : 0; break;   // 0x158
        case 1: stance = (rng.next_u32() & 1u) != 0 ? 2 : 1; break;   // 0x159
        case 2: stance = 3; break;
        default: break;
    }
    const bool coup = (a.weapon == 9 || a.weapon == 10) && stamina(v21) == 1 && hit;
    const std::uint8_t move = select_move(a.anim_set, stance, coup, rng);
    rec.move = move;
    a.action = move_action(move);
    if (move == 14 && (a.facing & 1) == 0)   // the kick turns the BODY, not the word
        a.facing = a.facing == 0 ? 7 : static_cast<std::uint8_t>(a.facing - 1);
    const data::CartRow* row = nullptr;
    if (t.cart) {
        if (hit) {
            rec.word &= ~kFront;
            row = draw_row(*t.cart, move, kHitFront, rng, rec.cart_row);        // 0x165
        } else if ((rec.word & kFront) != 0) {
            row = draw_row(*t.cart, move, kNonHitFront, rng, rec.cart_row);     // 0x167
        } else {
            row = draw_row(*t.cart, move, kNonHitBehind, rng, rec.cart_row);    // 0x166
        }
    }
    if (row) {
        rec.trigger = row->trigger_frame;
        rec.word = (row->miss_turns & 1) != 0 ? (rec.word | kMissTurns) : (rec.word & ~kMissTurns);
    }
    a.anim_id = remap(t, a);
    return true;
}

void bout_apply(const BoutTables& t, Entity& d, BoutRecord& rec, BoutRecord* att_rec,
                IRng& rng) {
    const std::uint32_t v3 = rec.word;
    const std::uint8_t action_before = d.action;
    if (action_before == 23) rec.cart_row = 0;
    if (!att_rec || !t.cart) return;
    // The attacker's request bit clears on every apply; results 4/5/6/9 set it
    // (and 0xB/0xC, whose test is the opposite: only when already down).
    const std::uint32_t att_word = att_rec->word & ~kSidestep;
    att_rec->word = att_word;
    const int v48 = abs_diff(facing(v3), facing(att_word));
    rec.word = (v48 < 2 || v48 > 6) ? (v3 & ~kFront) : (v3 | kFront);
    const std::uint32_t v54 = rec.word;
    const bool hit = (v54 & kHit) != 0;
    const data::CartRow* row = nullptr;
    if (hit)
        row = (v54 & kFront) != 0
                  ? draw_row(*t.cart, rec.move, kHitFront, rng, rec.cart_row)       // 0x169
                  : draw_row(*t.cart, rec.move, kHitBehind, rng, rec.cart_row);     // 0x16A
    else
        row = (v54 & kFront) != 0
                  ? draw_row(*t.cart, rec.move, kNonHitFront, rng, rec.cart_row)    // 0x16B
                  : draw_row(*t.cart, rec.move, kNonHitBehind, rng, rec.cart_row);  // 0x16C
    if (!row) return;
    int loss = 0;
    if (row->damage != 0) loss = static_cast<int>(rng.next_u32() % row->damage) + 1;   // 0x16D
    if (hit) {
        const int st = stamina(v54);
        rec.word = (v54 & ~kStaminaMask) |
                   (st <= loss ? 0u : static_cast<std::uint32_t>(st - loss) << 10);
    }
    rec.move = row->result;
    const auto request_sidestep_unless_down = [&] {
        if ((rec.word & kOutcomeMask) != 0x8000u) att_rec->word = att_word | kSidestep;
    };
    const auto request_sidestep_if_down = [&] {
        if ((rec.word & kOutcomeMask) == 0x8000u) att_rec->word = att_word | kSidestep;
    };
    switch (row->result) {
        case 0:
            d.action = 2;
            rec.word = with_outcome(rec.word, 0);
            break;
        case 1:
            d.action = (rec.word & 8u) != 0 ? 32 : 27;
            rec.word = with_outcome(rec.word, 0);
            break;
        case 2:
            d.action = 33;
            rec.word = with_outcome(rec.word, 1);
            break;
        case 3:
            rotate_by_diff(d, rec, v48);
            d.action = 17;
            rec.word = with_outcome(rec.word, 1);
            break;
        case 4:
            rotate_by_diff(d, rec, v48);
            d.action = 28;
            request_sidestep_unless_down();
            rec.word = with_outcome(rec.word, 2);
            break;
        case 5:
            d.action = 23;
            request_sidestep_unless_down();
            rec.word = with_outcome(rec.word, 2);
            rec.word = with_facing(rec.word, (d.facing + 4) & 6);
            break;
        case 6:
            if (action_before == 23) return;   // already in the spinning fall
            d.action = 22;
            request_sidestep_unless_down();
            rec.word = with_outcome(rec.word, 2);
            break;
        case 8:
            d.action = 21;
            rec.word = with_outcome(rec.word, 1);
            break;
        case 9:
            d.action = 18;
            request_sidestep_unless_down();
            rec.word = with_outcome(rec.word, 2);
            break;
        case 0xA:
            d.action = 20;
            rec.word = with_outcome(rec.word, 0);
            break;
        case 0xB:
            if (action_before == 23) swap_facing_flip(d, rec);
            d.action = 48;
            request_sidestep_if_down();
            rec.word = with_outcome(rec.word, 1);
            break;
        case 0xC:
            if (action_before == 23) swap_facing_flip(d, rec);
            d.action = 19;
            request_sidestep_if_down();
            rec.word = with_outcome(rec.word, 0);
            break;
        default:   // 7: the current action plays on
            break;
    }
    d.anim_id = remap(t, d);
    rec.trigger = static_cast<std::uint8_t>(bout_anim_frames(t, d.anim_id, d.facing));
    if (row->result != 7) d.frame = 0;
}

}  // namespace goc::core
