// (Gap 2, main's ruling): the gang-occupant claim arms of the cell occupier
// setter 0x525710 (cell vt+0xAC).
#pragma once

#include "core/entity/entity.h"
#include "core/map/city_grid.h"

namespace goc::core {

// Retail's install arm for a class-28/31 occupier (the gang +0x84 & 0x1F) or a class-30
// GangCommand (+0xF8) steps the cell's block claim byte +0x6A+g up (0x525710 L637 / L678)
// and sets the gang's +0x54C bit (0x405420 -> 0x411E80); the teardown arm steps it down
// (L155 / L184) and clears the bit when the byte reaches 0 (0x40200E -> 0x411EC0). The
// recode's claimed_blocks counts the blocks whose byte is above 0, which is the bit, so one
// step per change of the cell's gang host (Cell::runner_gang) carries both. A change from
// gang a to gang b is a's teardown and b's install; no change steps nothing (a new manager
// stationed on a gang's own cell, a host that stays).
// (CLAIM-ARMS, main's approval): the install arm's racket follow-up. A gang
// occupier's install (0x525710's class-28/31 arm L637-L650, class-30 arm L671-L676) ends
// `if (!vt+0x60(g)) vt+0xB4(command, 0)`: vt+0x60 = 0x61FCA0 is true only when the cell's
// racket owner (vt+0xB0) is gang g, and vt+0xB4 = 0x526570 is the racket setter - the old
// owner's teardown (vt+0x98, its known bit; the claim -1 @0x5265E4) and the new owner's
// install (vt+0x94, its known bit; the claim +1 @0x52682A). So a gang that hosts a cell holds
// its racket too. The tier stamp is the recode's (World's install_racket: the block's
// protection tier toward g, 2 when unset). Not ported: 0x526570's vt+0x9C (every known bit
// cleared before the install), as the recode's other racket writers.
inline void host_takes_racket(CityGrid& grid, Cell& m, int g) {
    if (g < 0 || g > 3 || m.racket_gang == g) return;
    if (m.racket_gang >= 0) {
        conceal_cell_from_gang(m, m.racket_gang);
        grid.step_block_claim(m.fine_col, m.fine_row, m.racket_gang, -1);
    }
    m.racket_gang = static_cast<std::int8_t>(g);
    set_gang_nibble(m, g, 0);   // Y3: 0x526570 L167, vt+0xA4(new owner, 0)
    grid.step_block_claim(m.fine_col, m.fine_row, g, +1);
    m.known_mask |= static_cast<std::uint8_t>(1u << static_cast<unsigned>(g));
    const auto* tiers = grid.block_prot_levels(m.fine_col / 5u, m.fine_row / 5u);
    m.racket_level = (tiers && (*tiers)[static_cast<std::size_t>(g)] > 0)
                         ? (*tiers)[static_cast<std::size_t>(g)]
                         : 2;
}

// S41 (CLAIM-ARMS): 0x525710's class-15 install arm (a new keeper: the sale's vt+0xE8 =
// 0x626FA0 builds one, 0x5A1580, and installs it through vt+0xAC) ends vt+0xB4(0, 0): the
// racket is cleared through 0x526570's teardown (the owner's known bit, vt+0x98, and its
// claim -1 @0x5265E4).
inline void keeper_install_clears_racket(CityGrid& grid, Cell& m) {
    set_vacant(m, false);   // W6: the keeper's install, 0x525710's tail vt+0xD8(0)
    clear_gang_nibbles(m);  // Y3: a new occupier, 0x525710 L127-L131
    if (m.racket_gang < 0) return;
    conceal_cell_from_gang(m, m.racket_gang);
    grid.step_block_claim(m.fine_col, m.fine_row, m.racket_gang, -1);
    m.racket_gang = -1;
    m.racket_level = 0;
    m.biz_prot_demand = 0;
}

// S41 (CLAIM-ARMS): an install also runs the racket follow-up (host_takes_racket), also
// when the host gang stays (a new manager is a new occupier: 0x525710 returns early only
// for the same occupier object). A teardown (gang -1) leaves the racket to its caller: the
// null arm clears it (vacate_cell), a keeper install clears it (keeper_install_clears_racket);
// what retail's cell holds after a released manager is not established (World::
// release_gang_member).
inline void set_gang_host(CityGrid& grid, Cell& m, int gang) {
    const int old = m.runner_gang;
    // (NIBBLES-40): a gang host's install (a new occupier object) or teardown is
    // 0x525710 with a new occupier, which writes vt+0xA4(g, 0) for g = 0..3 (L127-L131).
    if (old != gang || gang >= 0) clear_gang_nibbles(m);
    if (old != gang) {
        grid.step_block_claim(m.fine_col, m.fine_row, old, -1);
        m.runner_gang = static_cast<std::int8_t>(gang);
        grid.step_block_claim(m.fine_col, m.fine_row, gang, +1);
    }
    if (gang >= 0) {
        host_takes_racket(grid, m, gang);
        set_vacant(m, false);   // W6: 0x525710's install tail vt+0xD8(0) (a Lot stays vacant)
    }
}

// (SHOP-VACATE): 0x525710 with a null occupier (cell vt+0xAC(0)) on
// a business master. The old occupier leaves: a class-28/31 / class-30 gang host steps the
// block claim down (the teardown arm, set_gang_host(-1)); a class-15 keeper is taken off the
// map (vt+8 = 0x5A3830). Then vt+0x9C (0x527910: +0x28 &= ~0xF, every gang's known bit) and
// the null arm (L589-L593): vt+0xD8(1) (+0x28 bit 4, the vacant flag), vt+0xBC(4) (+0x34 := 4,
// the closure the money tick 0x626DC0 counts down before the shop trades again) and
// vt+0xB4(0, 0) (0x526570's teardown: the racket owner's claim step @0x5265E4, the racket
// cleared, @0x5264A4). The vacant flag is kept (Cell::vacant). The
// per-gang +0x40 nibbles go to 0 (vt+0xA4(g, 0), L127-L131); the racket clear takes the
// demand word with it.
inline void vacate_cell(CityGrid& grid, Cell& m) {
    set_gang_host(grid, m, -1);
    clear_gang_nibbles(m);
    m.runner_entity = 0;
    m.occupied = 0;
    m.known_mask = 0;
    if (m.racket_gang >= 0) grid.step_block_claim(m.fine_col, m.fine_row, m.racket_gang, -1);
    m.racket_gang = -1;
    m.racket_level = 0;
    m.biz_prot_demand = 0;
    m.closed_weeks = 4;
    set_vacant(m, true);   // W6: the null arm's vt+0xD8(1) (L589)
}

// The head of the business master's weekly cell tick 0x6272B0 (vt+0x18 of vt 0x780AC0, the
// rollover's 0x557A40 block walk, L433): an occupier (vt+0xA8) whose +0x24 & 0x38000000 is
// 0x10000000 (dead) or 0x18000000 (removed) is torn down, vt+0xAC(0) = 0x626F90 -> 0x525710.
// No death path detaches a front's manager from his cell (0x6F22D0's dead arm L1165 /
// L2416), so a business whose tag-28 manager died during the week falls vacant here. The
// warehouse weekly 0x52D330 (vt 0x77F8B0) and the charity weekly 0x55F270 (vt 0x77FAC8) open
// with the same test (their vt+0xAC 0x52CFA0 / 0x55ECE0 reach 0x525710 for a master). A
// class-15 keeper's own death (0x5A3A70 -> vt+8 0x5A3830) detaches him at once, so the
// recode's keepers (cell bytes, no life state) never reach this test.
inline void weekly_dead_occupier_teardown(CityGrid& grid, const EntityStore& store) {
    const auto& all = store.all();
    for (Cell& c : grid.cells_mutable()) {
        if (c.master_col != 0xFFFF || c.master_row != 0xFFFF) continue;
        if (c.type != 3 && c.type != 9 && c.type != 6 && c.type != 7) continue;
        if (c.runner_entity == 0 || c.runner_entity > all.size()) continue;
        if (all[c.runner_entity - 1].alive) continue;
        vacate_cell(grid, c);
    }
}

}  // namespace goc::core
