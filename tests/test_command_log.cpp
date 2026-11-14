// pins: the command log + replay (game/command_log.h) —
// every SimCommand recorded with its tick, the log file round trip, and a
// replay of a recorded session (variable frame pacing, live commands)
// reproducing the sim's state hash on a fresh world.
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <variant>
#include <vector>

#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "game/command_log.h"
#include "game/sim_commands.h"
#include "game/world_queries.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::game::CmdId;
using goc::game::CommandLog;
using goc::game::CommandRecord;
using goc::game::SimCommands;

namespace {

std::optional<goc::core::World> cl_scene1() {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat",
                    std::ios::binary);
    if (!f) return std::nullopt;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f),
                         std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    goc::core::World w;
    if (!w.load(secs)) return std::nullopt;
    return w;
}

std::size_t first_member(const goc::core::World& w, int gang, int tag) {
    const auto& all = w.entities().all();
    for (std::size_t i = 0; i < all.size(); ++i)
        if (all[i].kind == goc::core::EntityKind::Person && all[i].alive &&
            all[i].gang == gang && all[i].raw_tag == tag)
            return i;
    return SIZE_MAX;
}

}  // namespace

// The log records each command once, with the tick it ran at and the id
// it FIRED (set_paused -> Pause / Unpause), whatever the result.
GOC_TEST(command_log_records_tick_id_payload) {
    goc::core::World w;
    SimCommands sc(w);
    CommandLog log;
    sc.set_log(&log);
    sc.set_paused({true});
    sc.set_paused({false});
    sc.set_speed({2});
    sc.plan_remove({7, 3});   // refuses (no gang 7) — still recorded
    sc.begin_working_week();
    const auto& r = log.records();
    EXPECT_EQ(r.size(), static_cast<std::size_t>(5));
    if (r.size() != 5) return;
    EXPECT(r[0].id == CmdId::Pause);
    EXPECT(r[1].id == CmdId::Unpause);
    EXPECT(r[2].id == CmdId::SetSpeed);
    EXPECT(r[3].id == CmdId::PlanRemove);
    EXPECT(r[4].id == CmdId::BeginWeek);
    EXPECT_EQ(std::get<goc::game::SetSpeedCmd>(r[2].payload).level, 2);
    EXPECT_EQ(std::get<goc::game::PlanRemoveCmd>(r[3].payload).entry, 3u);
    EXPECT(std::holds_alternative<std::monostate>(r[4].payload));
    for (const CommandRecord& rec : r) EXPECT_EQ(rec.tick, w.sim_ticks());
    // Detached: nothing more is recorded.
    sc.set_log(nullptr);
    sc.set_speed({0});
    EXPECT_EQ(log.records().size(), static_cast<std::size_t>(5));
}

// The file round trip keeps every field (an order with an area bitmap, a
// string payload, the start hash); a truncated or foreign buffer refuses.
GOC_TEST(command_log_file_round_trip) {
    CommandLog log;
    log.start_hash = 0x1122334455667788ull;
    goc::core::Order o;
    o.kind = goc::core::OrderKind::Patrol;
    o.dest_col = 41;
    o.dest_row = 17;
    o.target_index1 = 9;
    o.money = -250;
    o.crew = 3;
    o.area.resize(40, 32);
    o.area.set(5, 6);
    log.stage(120, goc::game::IssueOrderCmd{1, 22, o});
    log.commit(CmdId::IssueOrder);
    log.stage(121, goc::game::SetHumanGangNameCmd{"The Untouchables"});
    log.commit(CmdId::SetHumanGangName);
    log.stage(400, goc::game::ResourceCmd{12, 3, 1500});
    log.commit(CmdId::BuyWeapon);
    log.stage(400, std::monostate{});
    log.commit(CmdId::BeginWeek);
    const std::vector<std::uint8_t> bytes = goc::game::serialize(log);
    CommandLog back;
    EXPECT(goc::game::deserialize(bytes, back));
    EXPECT_EQ(back.start_hash, log.start_hash);
    EXPECT_EQ(back.records().size(), static_cast<std::size_t>(4));
    if (back.records().size() != 4) return;
    const auto& io = std::get<goc::game::IssueOrderCmd>(back.records()[0].payload);
    EXPECT_EQ(back.records()[0].tick, 120u);
    EXPECT_EQ(io.unit, 22u);
    EXPECT(io.order.kind == goc::core::OrderKind::Patrol);
    EXPECT_EQ(io.order.dest_col, 41);
    EXPECT_EQ(io.order.money, -250);
    EXPECT_EQ(io.order.crew, 3);
    EXPECT(io.order.area.test(5, 6));
    EXPECT(!io.order.area.test(6, 5));
    EXPECT(std::get<goc::game::SetHumanGangNameCmd>(back.records()[1].payload)
               .name == "The Untouchables");
    EXPECT_EQ(std::get<goc::game::ResourceCmd>(back.records()[2].payload).price,
              1500);
    EXPECT(back.records()[3].id == CmdId::BeginWeek);
    // Truncated / foreign buffers refuse and leave `out` alone.
    std::vector<std::uint8_t> cut(bytes.begin(), bytes.end() - 3);
    CommandLog none;
    EXPECT(!goc::game::deserialize(cut, none));
    EXPECT(none.records().empty());
    std::vector<std::uint8_t> foreign = bytes;
    foreign[0] = 'X';
    EXPECT(!goc::game::deserialize(foreign, none));
}

// The replay contract: a session recorded under uneven frame pacing (multi-
// tick pumps, a pause, a speed change, live orders) replays one tick per
// pump on a fresh Scene1 world to the SAME state hash at the same tick.
GOC_TEST(command_log_replay_reproduces_the_session) {
    auto a = cl_scene1();
    auto b = cl_scene1();
    if (!a || !b) {
        std::printf("  (no install - skip)\n");
        return;
    }
    SimCommands sa(*a);
    CommandLog log;
    log.start_hash = goc::game::replay_state_hash(*a);
    sa.set_log(&log);
    const int h = goc::game::human_gang_idx(*a);
    const std::size_t u = h >= 0 ? first_member(*a, h, 29) : SIZE_MAX;
    EXPECT(u != SIZE_MAX);
    if (u == SIZE_MAX) return;
    const double pace[] = {0.05, 0.11, 0.023, 0.2, 0.07};
    for (int fr = 0; fr < 240; ++fr) {
        a->advance(pace[fr % 5]);
        if (fr == 10) sa.set_speed({2});
        if (fr == 30 || fr == 150) {
            goc::core::Order o;
            o.kind = goc::core::OrderKind::GoTo;
            const auto& e = a->entities().all()[u];
            o.dest_col = static_cast<std::uint16_t>(e.fine_col + 6);
            o.dest_row = static_cast<std::uint16_t>(e.fine_row + 2);
            sa.issue_order({static_cast<std::uint32_t>(h),
                            static_cast<std::uint32_t>(u), o});
        }
        if (fr == 60) sa.set_paused({true});
        if (fr == 64) sa.set_paused({false});
        if (fr == 90) sa.cheat_cash({static_cast<std::uint32_t>(h), 5000});
        if (fr == 200) sa.stop_unit({static_cast<std::uint32_t>(h),
                                     static_cast<std::uint32_t>(u)});
    }
    const std::uint64_t end = a->sim_ticks();
    EXPECT(end > 0);
    EXPECT_EQ(log.records().size(), static_cast<std::size_t>(7));
    // Through the file, as a bug-repro log would travel.
    CommandLog file;
    EXPECT(goc::game::deserialize(goc::game::serialize(log), file));
    SimCommands sb(*b);
    const goc::game::ReplayResult rr = goc::game::replay(*b, sb, file, end);
    EXPECT(rr.ok);
    if (!rr.ok) std::printf("  replay: %s\n", rr.error.c_str());
    EXPECT_EQ(rr.applied, static_cast<std::size_t>(7));
    EXPECT_EQ(b->sim_ticks(), end);
    EXPECT(goc::game::replay_state_hash(*b) == goc::game::replay_state_hash(*a));
    // A different start refuses up front (the start-hash key).
    auto c = cl_scene1();
    SimCommands scc(*c);
    c->advance(1.0);
    EXPECT(!goc::game::replay(*c, scc, file, end).ok);
}
