// The command log + replay. Every SimCommand is recorded
// with the sim tick it ran at (World::sim_ticks()), its stable CmdId (the
// id the command fired: the retail net-command number where one exists,
//) and its plain payload. Replaying the log against the same
// starting world reproduces the session: the sim is a pure function of
// (state, tick_count), commands only ever run BETWEEN pumps, so
// stepping one tick at a time and applying each record once the world
// reaches its tick lands every command at the same point of the tick
// stream as the recording did. The foundation for lockstep multiplayer
// (the records are the net messages) and bug repro (a log file).
//
// Contract scope (recorded reduction): the replay reproduces the SIM — the
// state the GOCS image + World::state_hash_combined() cover. The
// presentation feed drains (take_telegrams / take_retired_telegrams /
// erase_telegram / take_reveal_flips) are not commands and are not
// replayed: the telegram feed is not part of the saved state. The session
// start (scenario / seed / menu knobs) is the caller's — a log carries the
// starting world's state hash so a replay can refuse the wrong start.
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <variant>
#include <vector>

#include "game/sim_commands.h"

namespace goc::game {

// Every payload a SimCommands method takes (monostate = the payload-free
// verbs: hire_all_to_pool / begin_working_week / enter_planning).
using CmdPayload =
    std::variant<std::monostate, IssueOrderCmd, ArmedOrderCmd, StopUnitCmd,
                 PlanRemoveCmd, SetPayCmd, SetManagerWageCmd, PromoteCmd,
                 AssignTeamCmd, DemoteCmd, HireCmd, LieutenantAreaCmd, HireAsMemberCmd,
                 DismissCmd, KillMemberCmd, GangCmd, BribeOfficialCmd,
                 SetEvadeTaxCmd, SnitchBuyCmd, SetPrisonerActionCmd, SetPrisonerCursorCmd,
                 SetStanceCmd, CellCmd, CellGangCmd, BuyArmoryCmd,
                 ResourceCmd, SetSpeedCmd, SetPausedCmd, SetGangColourCmd,
                 ToggleGenMuteCmd, SetValueCmd, SetHumanGangNameCmd, SetTeamNameCmd,
                 SetCareerStampCmd, SetPlanningEnabledCmd, CheatCashCmd,
                 CellToggleCmd>;

// The sim-state key a log is checked by: one FNV-1a fold of the GOCS
// writer's per-section hashes (debug_save_section_hashes) minus the
// informational hdr_meta — the same digest as World::state_hash_combined.
std::uint64_t replay_state_hash(const core::World& w);

struct CommandRecord {
    std::uint64_t tick = 0;   // World::sim_ticks() when the command ran
    CmdId id{};               // the id the command fired
    CmdPayload payload;
};

class CommandLog {
public:
    // The starting world's replay_state_hash() (0 = unchecked).
    std::uint64_t start_hash = 0;

    // SimCommands' recording pair: stage() at a command's entry (tick +
    // payload), commit() at its fire() (the id it fired). A command always
    // fires exactly once, so every staged record commits.
    void stage(std::uint64_t tick, CmdPayload payload) {
        staged_.tick = tick;
        staged_.payload = std::move(payload);
    }
    void commit(CmdId id) {
        staged_.id = id;
        records_.push_back(std::move(staged_));
        staged_ = {};
    }

    const std::vector<CommandRecord>& records() const { return records_; }
    std::vector<CommandRecord>& records() { return records_; }
    void clear() {
        records_.clear();
        start_hash = 0;
    }

private:
    CommandRecord staged_;
    std::vector<CommandRecord> records_;
};

// Run one record through the matching SimCommands method (the CmdId names
// the method: every id is fired by exactly one). A record whose payload
// does not match its id refuses with reason "bad payload".
CmdResult apply_record(SimCommands& sc, const CommandRecord& r);

struct ReplayResult {
    bool ok = false;
    std::size_t applied = 0;   // records applied
    std::string error;         // why the replay stopped (empty on ok)
};

// Replay `log` on `world` (the same start the recording had) through `sc`
// (bound to `world`), then run on to `end_tick`. Steps one tick per pump
// (advance(tick_seconds())). Fails when the world cannot reach a record's
// tick (a pause / planning halt the recording left by a command that is
// not there = a diverged start) or passes it.
ReplayResult replay(core::World& world, SimCommands& sc,
                    const CommandLog& log, std::uint64_t end_tick);

// The log file: "GOCL" + u32 version + u64 start_hash + u64 count + the
// records (u64 tick, u16 id, u8 payload index, the payload's fields
// little-endian). deserialize() refuses a bad magic / version / truncation.
std::vector<std::uint8_t> serialize(const CommandLog& log);
bool deserialize(std::span<const std::uint8_t> bytes, CommandLog& out);

}  // namespace goc::game
