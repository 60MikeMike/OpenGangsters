// Order execution layer over the movement core (§2).
// Live behaviors this increment: GoTo (0x00; dest 0xFFFF completes
// immediately, per the exec dispatch), Patrol (0x0E; anchor + radius walk
// legs approximating the 40x32 area bitmaps), ReturnToBase (0x10) and
// Stand (0x04). Other kinds complete as soon as they become current (the
// original's dispatch-default = complete-and-start-next) until their
// executors land.
#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <string>
#include <utility>
#include <vector>

#include "core/combat/bout.h"
#include "core/combat/choreo.h"
#include "core/combat/combat.h"
#include "core/entity/entity.h"
#include "core/fire/fire_system.h"
#include "core/map/city_grid.h"
#include "core/move/movement.h"
#include "core/orders/order_results.h"
#include "core/orders/orders.h"
#include "core/rng/rng.h"
#include "core/sim/gang.h"
#include "core/sim/telegrams.h"
#include "data/scenario/econ_state.h"
#include "data/xtx/combat_tables.h"
#include "data/xtx/constants.h"
#include "data/xtx/gen_tables.h"

namespace goc::core {

// World-side business operations the executors trigger (SetUpBusiness
// converts fronts / builds on lots — install lives on the World because it
// touches EconState NumberPresent bookkeeping and the churn machinery).
class IBusinessOps {
public:
    virtual ~IBusinessOps() = default;
    // Illegal set-up (mode 2; 0x4CD2E0 case 2 -> 0x556110 case 2): the Lot at
    // (fc, fr) becomes a type-2 premises cell behind the front (front_col,
    // front_row), run by the builder (entity index `builder`).
    virtual bool install_illegal(std::uint32_t fc, std::uint32_t fr, int type,
                                 int gang, std::int32_t money, std::uint16_t front_col,
                                 std::uint16_t front_row, std::size_t builder) = 0;
    // Legal build (mode 3): develop a Lot cell into a gang-run business.
    virtual bool build_legal(std::uint32_t fc, std::uint32_t fr, int kind,
                             int gang, std::int32_t money) = 0;
    // S40: the warehouse (mode 6) and charity (mode 7) Set Up, 0x4CD2E0 cases 6 / 7
    // -> 0x556110 cases 6 / 7; `kind` = the order's kind byte inside its group.
    virtual bool build_civic(int mode, std::uint32_t fc, std::uint32_t fr, int kind,
                             int gang, std::int32_t money) = 0;
    // The buy settle's vacant arm (0x4CC8F0 L310-L318): the master is razed through
    // 0x557AF0 (thunk 0x4095E8), then the cell at the master's position takes vt+0xD8(1)
    // and the buyer's command (vt+0xAC). False = no such cell.
    virtual bool buy_vacant(std::uint32_t fc, std::uint32_t fr, int gang) = 0;
};

// Politics/legitimacy state (A6): tax ledger, election campaigns, the
// go-straight mode. Owned by the World; mutated by the politics executors.
struct PoliticsState {
    std::array<std::int64_t, 4> tax_due{};       // accrued 10% of positive net
    std::array<std::int64_t, 4> tax_paid{};      // lifetime paid (ledger row)
    std::array<bool, 4> tax_evading{};           // EvadeTax mode (FBI risk)
    std::array<bool, 4> campaigning{};           // RunForOffice active
    std::array<std::int64_t, 4> campaign_spend{};
    std::array<bool, 4> straight{};              // GoStraight mode
    int mayor_gang = -1;                         // election winner (-1 none)
    // The lawyer's employed-police book (gang+0x48C lawyer +0xD8
    // officers count — the FBI corruption-purge story gates on the four
    // gangs' books exceeding 100, 0x59B9C0). One Employ Police purchase
    // greases one precinct.
    std::array<std::int32_t, 4> employed_police{};
    // ---- election race (16a; retail race record
    // 0x4BBD30 {principals +0xC/+0x10, extras[4], tallies[6]}): both
    // principal slots are NPC officials drawn from the judges pool
    // (ElectionRace_Begin 0x4BCD00 — the incumbent defends iff alive; two
    // officials stand when the mayor is dead); the up-to-4 gang extras are
    // the campaigning[] flags above. Principals are entity index1 refs
    // into the tag-21 officials; 0 = slot empty (a GANG mayor defends
    // through its own weighted score, no person principal).
    // race_active = the race is RUNNING (phases 1..5: the news/UI flag);
    // it drops on the phase-6 result week, one rollover before the record
    // resets (phase 7 -> 0).
    bool race_active = false;
    bool race_by_death = false;             // "ELECTION CALLED AS MAYOR DIES!"
    std::uint32_t principal_a_index1 = 0;   // slot 1 (+0xC)
    std::uint32_t principal_b_index1 = 0;   // slot 2 (+0x10)
    // The seated NPC mayor person (0 = City Hall NPC but unnamed — the
    // scenario-load default; an official wins -> he is seated here and can
    // later DIE, which calls the death election).
    std::uint32_t mayor_person_index1 = 0;
    // ---- the retail race record 0x4BBD30 (city+0x2554) ----------
    // race_phase = record byte +1 (0 = no race; 0x4BCD00 begins at 1 with
    // the +4 repeat flag set, 0x4BD310 steps it weekly, 6 = election day,
    // 7 = reset). race_extras = +0x14..+0x20, the campaigning GANGS in
    // entry order (0x4BC040 appends, 0x4BC0A0 compacts; -1 = empty).
    // principal_a_is_mayor: slot 1 holds the incumbent mayor ORG record
    // (city[169]+72), not a drawn official — its attitude pair is the
    // CivicSentiment channel. tallies = +0x24 u32[6] (percentages, slot
    // order A, B, extras; recomputed by every tally call — derived, not
    // saved). drafted = the officials whose byte +0x80 "drafted" flag a
    // race begin / top-up set (never cleared by the election machine).
    std::uint8_t race_phase = 0;
    bool race_repeat = false;
    bool principal_a_is_mayor = false;
    std::array<std::int8_t, 4> race_extras{{-1, -1, -1, -1}};
    std::array<std::int32_t, 6> tallies{};
    std::vector<std::uint32_t> drafted;
    // The mayor org (city[169]) and its official record's +0x70 counter:
    // 0x4C32F0 counts it weekly and begins a race when it passes 21 (then
    // 0); a new org (ctor 0x4C2E20) starts at 4. No org (the seated mayor
    // died) -> no counter until an official wins.
    bool mayor_org = true;
    std::int32_t mayor_counter = 4;
};

// The armory stride shared with World::kArmorySlots (order executors index
// the flat armories vector; the World owns the authoritative constant —
// kept in lockstep by a static_assert in world.cpp).
inline constexpr std::size_t kOrderArmorySlots = 10;
// S28: the gang's bomb stock, the +0x340 word (World::kArmoryBomb; the bomb
// exec 0x4D2950 reads it @0x4D2CE1). Kept in lockstep by a static_assert in world.cpp.
inline constexpr std::size_t kOrderBombSlot = 5;

// The person +0xC4 carried-weapon codes that SHOOT in
// 0x4D6E40 (1 rifle / 2 shotgun / 3 tommy / 9 pistol / 10 twin pistols),
// and each code's gang stock dword (+0x32C twins / +0x330 pistol / +0x334
// shotgun / +0x338 rifle / +0x33C tommy — the 0x6F84B0 death decrement and
// the 0x6D8D10 hire increment agree) as a recode armory slot; -1 = no gun.
// (1): one class-35 newspaper organisation of the
// city+0x44 list — its office fine cell (Pos6 +0xCC/+0xCE) and its M-base
// per-gang attitude pair (+0x18 / +0x1C), which the kind-139 Newspaper buy
// (0x4CC8F0) halves / lowers by 64 for the buyer. GOCS v37 tail (d).
struct NewspaperOrg {
    std::int16_t office_col = -1, office_row = -1;
    std::array<std::uint8_t, 4> hostility{128, 128, 128, 128};
    std::array<std::uint8_t, 4> fear{128, 128, 128, 128};
};

inline constexpr bool is_gun_code(std::uint8_t w) {
    return w == 1 || w == 2 || w == 3 || w == 9 || w == 10;
}
inline constexpr int gun_armory_slot(std::uint8_t w) {
    switch (w) {
        case 9: return 0;    // Pistol
        case 2: return 1;    // Shotgun
        case 3: return 2;    // Tommy Gun
        case 1: return 6;    // Rifle
        case 10: return 7;   // Twin Pistols
        default: return -1;
    }
}
// Each gun code's crew-head armory dword as an index
// into Entity::lt_armory (+0x184 + 4*i; the 0x494410 locals, the cmd27
// table, Person_DropWeapon 0x6F8D70 agree); -1 = no gun.
inline constexpr int lt_armory_slot(std::uint8_t w) {
    switch (w) {
        case 10: return 0;   // +0x184
        case 9: return 1;    // +0x188
        case 2: return 2;    // +0x18C
        case 1: return 3;    // +0x190
        case 3: return 4;    // +0x194
        default: return -1;
    }
}

// (14): the mayor org's per-gang sentiment pair — the
// retail city-hall official record's +0x18 hostility / +0x1C counter
// channels (game+0x2A4 +0x48, getters 0x5A2AB0/0x5A42B0). Written by the
// damage resolution (0x4DE430: 8x damage/100 for bomb cases, 4x for the
// block-walk cases), relieved x0.95 by the Donate exec (0x4CE3A0) and aged
// by the weekly officials pass; read by the police beat allocator
// (Mayor_ScalePoliceAllocation 0x4C3190: n*(sumDelta/4+355)/1320) and the
// week-end "MAYOR SLAMS THE MOB" story generator (0x599520 argmax).
struct CivicSentiment {
    std::array<std::uint8_t, 4> hostility{};   // +0x18[g] anti-gang anger
    std::array<std::uint8_t, 4> counter{};     // +0x1C[g] counter channel
};

// / S16: the police chief, the person the police
// force embeds at city+0x29C + 0x48 (vtable 0x77FC20, type 33). Per gang g: A =
// +0x18+g (0x5A2AB0 / vt+0x68 0x5A2C50 / vt+0x6C 0x5A2B10), B = +0x1C+g (0x5A42B0 /
// 0x5A42E0), C = +0x20+g (u8(Constants[73] + A - B), set at load, never written in
// play), and +0x24 bit 16+g, bribed by g (vt+0x34 0x5A3B50). Writes clamp to 0..255.
// The writers in play: the mayor's weekly pull of A (0x4C32F0) and the lawyer's
// kind-41 bribe (0x75F940). Officials 31's gate and Bribe 36's price read him.
struct PoliceChief {
    std::array<std::uint8_t, 4> a{};
    std::array<std::uint8_t, 4> b{};
    std::array<std::uint8_t, 4> c{};
    std::uint8_t bribed = 0;   // bit g = +0x24 bit 16+g
    // 0x5A4400: the resistance toward gang g.
    int res(int g) const {
        const auto i = static_cast<std::size_t>(g & 3);
        return (static_cast<int>(a[i]) - static_cast<int>(b[i]) + 256) >> 1;
    }
};
// 0x579820, the chief's vt+0x64 quote to gang g: Constants[118] (POLICE_CHIEF_BRIBE_BASE)
// + Constants[119] (POLICE_CHIEF_BRIBE_MULTIPLIER) * res(g) / 255.
std::int64_t police_chief_price(const PoliceChief& chief, int g,
                                const data::GameConstants* constants);

// Mutable world context for order executors that touch the map/economy
// (extortion writes racket owners; collections move money; kills fire the
// combat resolver; crimes file into the justice system).
struct OrderWorldContext {
    CityGrid* grid = nullptr;
    // The live entity store (the reveal riders' occupier-identity writes;
    // rebuilt per context refresh like every other pointer here — a moved
    // World re-stamps it, so it can never dangle across the test pattern
    // of returning World by value).
    EntityStore* store = nullptr;
    std::vector<GangDef>* gangs = nullptr;
    const data::EconState* econ = nullptr;
    const data::HitDamageTables* combat = nullptr;
    // W19-2: Cart.xtx melee attack->reaction rows (the
    // 0x5D2740/0x5D6B70 rows[section][rand%n] pick). Bound but currently
    // UNCONSUMED: its only consumer was the assault kill escalation that
    // retired (retail's row consumer 0x465C20 writes stamina, which
    // the recode does not model). Kept wired for that future stamina port.
    const data::CartTable* cart = nullptr;
    // Gang armories (n gangs x kOrderArmorySlots: pistol/shotgun/tommy/
    // sedan/bomb/armour + the rifle/twins/truck/speedster rows).
    // Shooters pick the best stocked weapon; bombers consume stock.
    std::vector<std::int32_t>* armories = nullptr;
    // (1): the city+0x44 newspaper orgs (kind-139 buy bonus); optional.
    std::vector<NewspaperOrg>* newspaper_orgs = nullptr;
    // The current week (Recruit join stamps); optional.
    const std::uint32_t* week = nullptr;
    // Justice pipeline (crime filing + arrests); optional.
    class JusticeSystem* justice = nullptr;
    // Politics state (bribes/tax/elections/go-straight); optional.
    PoliticsState* politics = nullptr;
    // Mayor-org sentiment channels (Donate relief writer); optional.
    CivicSentiment* mayor = nullptr;
    // / S16: the police chief (the AI lawyer's kind-41 bribe); optional.
    PoliceChief* chief = nullptr;
    // Business operations (SetUpBusiness executor); optional.
    IBusinessOps* biz_ops = nullptr;
    // Economy formula engine (value inputs for the 0x627F90 demand); optional.
    const class Economy* economy = nullptr;
    // Data\Constants.txt service (bribe quote bases/multipliers); optional.
    const data::GameConstants* constants = nullptr;
    // Fire/projectile system (bomb fuses, torch incendiaries, blasts).
    FireSystem* fire = nullptr;
    // Driver-based vehicle model (ai_Person_BeginTravel 0x4BFE00): far
    // travel legs stage a garage-car journey instead of walking; optional.
    class DrivingSystem* driving = nullptr;
    // Sim event counters + "[sim]" lines (observability); optional.
    struct SimTelemetry* telemetry = nullptr;
    // Each gang's leader, entity index + 1 (0 = none): retail's class-30 command
    // object, which the enter-building collector 0x665A90 never takes as a
    // defender; optional.
    const std::array<std::uint32_t, 4>* gang_command = nullptr;
    // Telegram producer sink (the retail Msg_* thunk sites live
    // in the exec bodies); optional — World wires its feed here.
    class TelegramFeed* telegrams = nullptr;
    // S23: each gang's +0x27C people up for recruitment (entity index + 1). An AI
    // gang's Recruit order appends to it (0x4CF0A0); optional.
    std::array<std::vector<std::uint32_t>, 4>* recruit_lists = nullptr;
    // S26: the city's reserve city+0x124; a listed man leaves it (0x4CF0A0 L632-L720).
    std::vector<std::uint32_t>* reserve_list = nullptr;
    // S34: the door points (0x607530, CivilianDirector::gang_door) the Collect walks to.
    const class CivilianDirector* civilians = nullptr;
    // DOOR-ANCHOR-B: 0x4C6A10 (thunk 0x403F44), is an officer watching that point
    // (World::look_police_watch_at); optional.
    std::function<bool(std::size_t, int, int, int, int)> police_watch_at;
};

// Live abduction record (the city+0x2A8 escort-controller list the kidnap
// exec and the police arrest escorts share — 12 §kidnap ph1). The
// player's prisoner-choice layer rides the record — a HUMAN-gang
// captive holds for the chosen action; AI captors keep the pre-wave-12
// auto-interrogate. Serialized in GOCS v22 (pre-v22 loads hold pending).
enum : std::uint8_t {
    kPrisonerHold = 0, kPrisonerInterrogate = 1, kPrisonerAssault = 2,
    kPrisonerKill = 3, kPrisonerRelease = 4,
};
// The event book's type-2 node (0x4386E0, a4 = 0): the human gang's man
// saw this rival there. Emptied with the rest of the log (0x437D70). GOCS v58.
struct SeenRival {
    std::uint32_t looker_index1 = 0;
    std::uint32_t seen_index1 = 0;
    std::uint16_t col = 0, row = 0;
    // The order copy of 0x4C9A60 case 20 (0x4386E0's a4). GOCS v59.
    bool has_order = false;
    OrderKind kind = OrderKind::Stand;
    std::uint16_t dest_col = 0xFFFF, dest_row = 0xFFFF;
    std::uint32_t target_index1 = 0;
    std::int32_t money = 0;
};
// One order just ended (0x4C5D70), for the world's stimulus 20. Transient.
struct EndedOrder {
    std::uint32_t entity_index = 0;
    OrderKind kind = OrderKind::Stand;
    std::uint16_t dest_col = 0xFFFF, dest_row = 0xFFFF;
    std::uint32_t target_index1 = 0;
    std::int32_t money = 0;
};
struct Abduction {
    std::uint32_t captor_index1 = 0;
    std::uint32_t captive_index1 = 0;
    // the queued choice. actions apply at once, so nothing reads
    // this; it stays for the v22 save bytes.
    std::uint8_t action = kPrisonerHold;
    std::uint16_t weeks_held = 0;          // rollovers survived in custody
    // (0x4D45B0 ph6): custody REGISTERED at the hideout — the retail
    // order completes there (the gang+0x17C prisoner record, ctor
    // sub_402635) and the captive stays held until the prisoner-choice
    // layer resolves it. Pre-custody entries (the grab/drag legs) still
    // ride the captor's live Kidnap order. Serialized in GOCS v27
    // (pre-v27 files can only carry pre-custody entries — the old model
    // released at completion — so held=false is exact for legacy loads).
    bool held = false;
    // The 0x5C record's report state. GOCS v58.
    std::uint8_t status = 0;   // +85: 0 held, 1 released, 2 killed (0x4AE3A0)
    bool talked = false;       // +8: set by 0x4A7A10's success, 743 reads it
    std::int32_t progress = 0;  // +76: the beating, 16 kills (0x4A7D00)
    bool read = false;         // 743 has opened the card (+18112[i] != 0)
    int read_cursor = 0;       // the card's entry, 226 / 227 (+18116[i])
    // +0xC persons and +0x2C cells, in that order on the card (0x4AFAD0): the subset
    // drawn at capture (0x4A6C60, draw_prisoner_told). 0x4A7A10 reveals exactly these.
    std::vector<std::uint32_t> told_persons;              // index + 1
    std::vector<std::pair<std::uint16_t, std::uint16_t>> told_cells;
};

class OrderSystem {
public:
    // Rebuild per-entity queues. `preserve` keeps existing queues + anchors
    // for entities that already had slots (mid-game roster growth): only
    // the movement-leg state resets (executors re-issue their legs).
    // preserve=false drops everything (fresh scenario load).
    void bind(EntityStore& entities, bool preserve = false);
    // The book grows over persons appended since the last bind /
    // extend (a mid-week spawn or hire). Every existing slot is left as it is:
    // bind(preserve) reset every executor's movement leg (they re-issued their
    // walks on the next tick) and re-anchored every report shadow.
    void extend(EntityStore& entities);
    // World context for economy-touching executors (extort/collect).
    void set_world(const OrderWorldContext& ctx) {
        world_ = ctx;
        world_owner_ = this;   // See live_store()
    }
    // Crime.xtx (the per-kind order times, game+0x16F8 + 32*kind): the
    // executors' Crime-table waits. Survives set_world refreshes.
    void set_crime_table(const data::CrimeTable* t) { crime_table_ = t; }
    // S32 (.1): whether this tick is a person update (the World's heavy phase,
    // city+0x86F8, the tick its movement steps on). Person_Tick 0x4C3DD0 runs the order
    // exec and the goal runner 0x6F22D0 in the same vt+0x4C call, so the execs step on
    // that tick. Transient: the World sets it every tick from its saved alternator.
    void set_person_update(bool v) { person_update_ = v; }

    // Append an order to an entity's queue.
    void assign(std::size_t entity_index, const Order& o);
    // Drop all of an entity's orders (player "stop" command, the weekly
    // recall). The man also leaves his squad, and a leader's men
    // are freed and lose their copies of his order. An Export's
    // loaded cases go back to the depot's fresh pool.
    void clear(std::size_t entity_index);
    // SQUAD-HEAD-FALL: a person's Die (vt+0x30) ran outside the order
    // system - the street bomb 0x722610 (@L53) or a set-on-fire 0x5DC080 with no door
    // (@L91) in the fire tick. For a class-28 / 31 head it runs the team arm of his
    // vt+0x30 (0x4C7700 / 0x496FF0 -> 0x4C8450, hand_over_team); anyone else is a no-op.
    void head_fell(std::size_t dead_index, EntityStore& entities) {
        (void)hand_over_team(dead_index, entities, nullptr);
    }
    // BURN-DEATH-KILL: the bookkeeping of a death no kill site
    // booked - a burning run's end (0x5D2740 case 9 -> vt+0x30), a set-on-fire with no
    // door (0x5DC080 @0x5DC203 -> vt+0x30), a fall's end (0x5D2740 case 4). Retail's
    // Msg_Dead 0x480530 is the Die's (class 31 0x496FF0 L613-L614) or the fall's end's
    // (L1712-L1713, after 0x712D30 = class 26..31; both skip gang 15), never a kill
    // site's; the fall's end then files the type-6 death-book record 0x43AB60(this, 2)
    // (L1715-L1716; not on the animSet-12 arm, L892-L915), which skips a person already
    // booked (0x43AB60 L39-L46: the blast's own record at the ignition, 0x524820 L386).
    // Nobody is credited: the Die and the fall take no killer and 0x5DC080 keeps no
    // igniter. `death_book` false = the animSet-12 arm (the kill counted, no record).
    void book_die(std::size_t dead_index, bool death_book = true);
    // The person is on this week's type-6 death book (0x43AB60's walk, L39-L46).
    bool death_booked(std::uint32_t index1) const;
    // (core/sim/street_look.cpp): the AI's own order writes.
    // set_order = Person_SetOrder 0x4C8A70 (the current order is replaced,
    // the pending book kept, the executor's leg state reset); engage = the
    // 0x6F7360 reactive Shoot push (a host order preempts the current one,
    // which resumes when the shot ends — OrderQueue::preempt).
    void set_order(std::size_t entity_index, const Order& o);
    void push_goal_host(std::size_t entity_index, const Order& o);
    void engage(std::size_t entity_index, std::uint32_t target_index1,
                std::uint32_t target_id);
    // The watch window's strip 102 / 103 (entity sub-commands 14 /
    // 15 through 0x487EF0.5). Player verbs only - no AI
    // or scheduler path calls them.
    // 0x4DBF10 "Cancel Order": a man who is neither arrested nor dead, with
    // a current order that is not ReturnToBase (kind 0x10), drops it and
    // takes his next order. False = refused / nothing to cancel.
    bool cancel_current(std::size_t entity_index);
    // 0x4DC130 "Wait": a man who is neither arrested nor dead and is not
    // already holding gets a GuardPosition hold at his cell over his current
    // order (which resumes after the hold), with the "I'm waiting to do the
    // %s order." telegram (0x481480) naming the order he held (0 = none);
    // no telegram for a policeman (gang 15). False = refused / holding.
    bool wait_hold(std::size_t entity_index);
    // 0x4DC2E0 "Continue": on a current GuardPosition hold, the done bit
    // (+12 |= 1); execute_guard ends the hold at its next step. False = no
    // hold.
    bool release_hold(std::size_t entity_index);
    const OrderQueue* queue(std::size_t entity_index) const;
    // Goal 13 runs whenever the Cart and hit tables are both loaded.
    // set_close_combat(false) is the tests' way back to the one-roll execute_assault
    // and Kidnap grab, which a world with no tables still runs (lists the
    // tests). A save loaded mid-fight finishes its fights whatever this says.
    void set_close_combat(bool on) { close_combat_ = on; }
    bool close_combat() const { return close_combat_; }
    bool in_close_combat(std::size_t entity_index) const;   // vt+0xB0 0x5DE500
    bool bout_holds_orders(std::size_t entity_index) const;
    // The weekly person reset 0x460300 deletes the person's order (L63-L67, @0x46038E),
    // and goal 13 sits on that order's goal stack (order +0x54, read by vt+0xB0
    // 0x5DE500): his fight ends with it, with no notify. He stands (L75-L78: action 2,
    // the row for his set, frame 0). The opponent's next mirror check finds no
    // goal 13 and re-targets or pops (order_bout.cpp). False when he was not fighting.
    bool end_bout_at_reset(std::size_t entity_index, MovementSystem& movement);
    const std::vector<BoutRecord>& bouts() const { return bouts_; }
    // Tests and QA views only: put tt and def in contact in goal 13 with tt
    // to pick next and def's state word as given (its outcome and stamina bits).
    // The kick and the coup need an opponent who is down or on his knees at a pick,
    // which a walk-on-top always prevents in play.
    void debug_stage_bout(std::size_t att, std::size_t def, std::uint32_t def_word,
                          MovementSystem& movement, IRng& rng);
    // Records the recode's update cap ended (order_bout.cpp); the soak pins it at 0.
    std::uint32_t bout_cap_hits() const { return bout_cap_hits_; }
    // The executor scratch for the police-standing probe.
    bool leg_active_of(std::size_t entity_index) const;
    int exec_phase_of(std::size_t entity_index) const;
    std::size_t active_orders() const;

    // One sim tick: progress current orders through the movement system.
    // tick_scale = the fast-forward tickScale (city+0x16D8): combat cadence
    // counters follow the anim cycle, which advances by tickScale per tick.
    void tick(MovementSystem& movement, EntityStore& entities, IRng& rng,
              int tick_scale = 1);

    // ESCORT-CAPTIVE-FBI-LIST: the head of the F.B.I. detail's weekly 0x580360
    // (L201-L286), run by the F.B.I. weekly 0x4F4340 over its details before its custody
    // walk: every live F.B.I.-detail ArrestEscort (kOrderFbiDetail) still holding its captive
    // delivers him. The World calls it at the head of the weekly justice pass.
    void fbi_detail_weekly(MovementSystem& movement, EntityStore& entities);

    // RAID-CREW-HOLD: the second crew loop of the class 28 / 31 submit (0x4D9FB0 /
    // 0x49A530 LABEL_102, @0x4DA727-@0x4DA81E): each man of the captive's +0x114 list the
    // World has just held (Entity::arrested, his escort_officer unset) loses his order and
    // goals (0x5631B0), is taken by the escorting officer (`officer`, the recode's detail)
    // and walks to the detail's spot (0x564060 to 0x60BAB0 of the detail's group) over a
    // 12000-tick goal 12 on the detail (0x565790). Returns how many men it took.
    int hold_detail_crew(std::size_t officer, std::uint32_t head_index1,
                         MovementSystem& movement, EntityStore& entities, IRng& rng);

    // Order feedback (refusal reasons / Msg_OrderFailed) accumulated since
    // the last drain — the UI/audio layer consumes and clears per frame.
    const std::vector<OrderFeedback>& feedback() const { return feedback_; }
    void clear_feedback() { feedback_.clear(); }

    // ---- wave-17 order-bark audio lane -------------------
    // Audio-side copies of the feedback rows, ACCUMULATED across sim ticks
    // (a frame can run several ticks at fast speed / low fps; the per-tick
    // self-drain above would drop earlier ticks' refusals before the frame
    // consumer sees them) and drained by the SoundEventService each frame.
    // Transient, never serialized, bounded (64 rows; live sessions drain
    // every frame, headless hosts without a service just stop appending).
    std::vector<OrderFeedback> take_audio_feedback() {
        std::vector<OrderFeedback> out;
        out.swap(audio_feedback_);
        return out;
    }
    // The collect sweep's exchange outcome — ONE per sweep
    // (0x4CD730 voices a single line after its one-pass serve @0x4CDD07:
    // rand+52 OkWeak, rand+56 NotPaying when any till came up short),
    // voiced at the first counter served. Same transient consumer-drained
    // contract as take_audio_feedback().
    struct ExchangeOutcome {
        std::uint32_t entity_index = 0;
        OrderKind kind = OrderKind::Stand;
        bool refused = false;
        std::uint16_t fc = 0, fr = 0;   // the counter (master) cell
    };
    std::vector<ExchangeOutcome> take_exchanges() {
        std::vector<ExchangeOutcome> out;
        out.swap(exchanges_);
        return out;
    }
    // The released-shot feed (core/combat ShotRelease) — one row per
    // release_shot, the same transient consumer-drained contract (bounded
    // at 256 rows).
    std::vector<ShotRelease> take_released_shots() {
        std::vector<ShotRelease> out;
        out.swap(released_shots_);
        return out;
    }
    // The live bullet-impact puffs (0x6201F0,
    // the city effect list +0x164) — each lives 32 ticks; presentation
    // reads them, nothing in the sim does. Transient (never serialized).
    const std::vector<ImpactPuff>& impact_puffs() const { return impact_puffs_; }
    // 0x5DBF30 vt+0xF8 — `victim` flees from
    // `threat` (entity indices): not already running, not inside a
    // building, not already on the flee goal. False when it did not start.
    bool start_flee(std::size_t victim, std::size_t threat, EntityStore& entities,
                    MovementSystem& movement);
    // The flee goal's end point (the GoTo start_flee preempts): 11 cells
    // straight away from `t` per axis, clamped to the map. The crew
    // flee (0x4CB790) aims its host order here.
    void flee_dest(const Entity& e, const Entity& t, int& col, int& row) const;

    // The Sound_PlayCombatOneShot 0x6ABCA0 feed (thunk 0x40577C)
    // — one cue per retail call: cat 3 at the 0x4DFCB0 grab, cat 6 at the
    // 0x4E0220 strike (+ its local-gang NoPlease bark), cats 3 / 4 / 5 from
    // the 0x6725A0 fight emitters. Same transient consumer-drained contract
    // as take_released_shots() (bounded at 256 rows).
    struct CombatSoundCue {
        std::uint8_t category = 0;        // 0x6ABCA0 a4
        // > 0x10 = a 0x6A89D0 anim-event row, not 0x6ABCA0:
        // kAnimStrike by the actor's anim set, kAnimThrow 48.
        static constexpr std::uint8_t kAnimStrike = 0x11, kAnimThrow = 0x12;
        static constexpr std::uint8_t kAnimCamera = 0x13;   // 0x19's row 62, ++ +123
        // goal 13's rows of 0x6A89D0: action 0xC kick, action 0xE coup.
        static constexpr std::uint8_t kAnimKick = 0x14, kAnimCoup = 0x15;
        std::uint8_t anim_set = 0;        // the actor's +0x58 at the event
        bool bark = false;                // 0x4E0220: + rand%3+45 (local gang)
        std::int8_t gang = -1;            // the actor's gang (bark gate)
        std::uint32_t actor_index1 = 0;   // 0 = an emitter (no actor)
        std::uint16_t col = 0, row = 0;   // world point (96*col + sub)
        std::int8_t sub_x = 48, sub_y = 48;
    };
    std::vector<CombatSoundCue> take_combat_cues() {
        std::vector<CombatSoundCue> out;
        out.swap(combat_cues_);
        return out;
    }
    // EMPLOY-POLICE-SQUAD (.2): the Employ Police order's 0x401F32 barks at the
    // lawyer, pushed only for a lawyer of the human gang (+0x74 == city+0x210): the consent
    // accepted 13, refused 13 with 66 in the second slot (0x75E0E0), the enlist 49 + rand() % 3
    // (0x75FFF0 ph1; the CRT rand, which the consumer rolls). Same transient consumer-drained
    // contract as take_combat_cues() (bounded at 64 rows, never serialized).
    struct EmployPoliceBark {
        std::uint32_t entity_index = 0;   // the lawyer
        std::uint8_t first = 0;           // 13, or 49 (the enlist base)
        std::uint8_t second = 0;          // 66 for the refusal, else 0
    };
    std::vector<EmployPoliceBark> take_employ_police_barks() {
        std::vector<EmployPoliceBark> out;
        out.swap(employ_police_barks_);
        return out;
    }
    // The 0x672540 emitter list (city+0x184), stepped by tick(); transient.
    std::size_t fight_emitter_count() const { return fight_emitters_.size(); }
    void debug_step_fight_emitters() { step_fight_emitters(); }   // tests
    void add_fight_emitter(int count, std::uint16_t col, std::uint16_t row,
                           std::int8_t sub_x, std::int8_t sub_y);

    // The week's order-result log (order_results.h; the type-0
    // / type-7 nodes 0x437DC0 appends via 0x6D9CA0). World empties it at
    // every week end and saves it (GOCS v45).
    const std::vector<OrderResult>& result_log() const { return result_log_; }
    void clear_result_log() { result_log_.clear(); }
    const std::vector<SeenRival>& seen_rival_log() const { return seen_rival_log_; }
    void clear_seen_rival_log() { seen_rival_log_.clear(); }
    // 0x4386E0 with its a4: the sighting that carries what he was doing.
    void book_seen_rival(const SeenRival& r) {
        if (seen_rival_log_.size() < 4096) seen_rival_log_.push_back(r);
    }
    std::vector<EndedOrder> take_ended_orders() {
        std::vector<EndedOrder> out;
        out.swap(ended_orders_);
        return out;
    }
    void book_seen_rival(std::uint32_t looker1, std::uint32_t seen1, std::uint16_t col,
                         std::uint16_t row) {
        if (seen_rival_log_.size() < 4096) {
            SeenRival r;
            r.looker_index1 = looker1;
            r.seen_index1 = seen1;
            r.col = col;
            r.row = row;
            seen_rival_log_.push_back(r);
        }
    }
    // AI-BUY-SETTLE: an AI Buy settles at the rollover, from the head
    // weeklies' report walk (0x48E140 vt+0x160 = 0x49B700): first each member's report on
    // his current order (0x4C7DE0 case 6, @0x4C7EDB: phase 4 and treasury +0x514 >= the
    // order's +0x1C, else a failed report), then the lieutenant's +0x258 book (0x49B700
    // case 6, @0x49B8B5), where a vacant site's done record waits. The book is emptied
    // after the walk (0x48E140 L215-L247). The settled order then ends (0x4C3AA0 deletes it
    // after the report, L22-L27). Saved (GOCS v95).
    struct BuyBookEntry {
        std::uint32_t settler_index1 = 0;   // the record's lieutenant (crew head)
        std::uint32_t buyer_index1 = 0;     // the man whose done path booked it
        Order order;
    };
    const std::vector<BuyBookEntry>& buy_book() const { return buy_book_; }
    void settle_week_buys(EntityStore& entities);
    // The 0x495770 OrderTarget handback at an order's end
    // (kinds 7 / 18 / 21 money moves; no-op for others). Public for tests.
    void order_target_handback(std::size_t person, OrderKind kind);
    // The week's press event book (the dword_7C0038 list's types 8
    // raid closure / 12 donation / 13 bid / 14 set-up). The
    // paper 0x596640 reads the closed week's records; 0x437D70 empties the
    // live list at every week end. GOCS v53 tail (both lists).
    struct NewsEvent {
        std::uint8_t type = 0;
        std::uint16_t col = 0, row = 0;
        std::uint8_t gang = 0;      // 12 / 13: u8 gang
        std::int32_t amount = 0;    // 12: i32 $
        std::uint8_t flag = 0;      // 8: the inline "led away" byte
    };
    void book_news_event(const NewsEvent& ev) { news_events_.push_back(ev); }
    void close_news_week() {
        news_closed_events_ = std::move(news_events_);
        news_events_.clear();
    }
    const std::vector<NewsEvent>& news_events() const { return news_events_; }
    const std::vector<NewsEvent>& news_closed_events() const {
        return news_closed_events_;
    }
    // 0x6D9CA0 + 0x437DC0 for one report: the merge into a node for the
    // same order (reporter + kind + cell; retail matches the order copy's
    // first word) or a new node. Public for tests.
    // A press walker's camera at its event frame (0x702B40 L80, 0x6A89D0).
    void push_camera_cue(const Entity& actor, std::size_t actor_index) {
        push_combat_cue(CombatSoundCue::kAnimCamera, actor, actor_index, false);
    }
    // (NIBBLES-40): 0x6DE6D0's +0x40 nibble arms for one report (order_system.cpp).
    void gang_report_nibbles(int g, OrderKind kind, std::uint16_t dest_col,
                             std::uint16_t dest_row, std::uint8_t code,
                             const std::vector<std::uint32_t>& names_index1);
    void log_order_result(std::size_t reporter_index, const Entity& reporter,
                          OrderKind kind, std::uint16_t dest_col,
                          std::uint16_t dest_row, std::uint8_t code,
                          const std::vector<std::uint32_t>& names_index1 = {},
                          std::uint32_t target_index1 = 0);
    // 0x4A6C60: what a prisoner could tell, drawn when custody registers. Public for tests.
    void draw_prisoner_told(Abduction& ab, EntityStore& entities);

    // UX10-01(c) reveal-toast feed: a W1 arrival / W2 watch-step reveal
    // that FLIPPED a venue's known bit (0 -> 1) for `gang` queues one
    // event (master-cell coords). Presentation-only — transient, never
    // serialized, bounded; the app drains per frame and shows the human
    // gang's flips as a toast. W4/W5/W6 (interrogation / paper / installs)
    // stay silent by design: the toast teaches the SCOUTING loop.
    struct RevealFlip {
        std::uint16_t fine_col = 0, fine_row = 0;
        std::int8_t gang = -1;
    };
    const std::vector<RevealFlip>& reveal_flips() const {
        return reveal_flips_;
    }
    void clear_reveal_flips() { reveal_flips_.clear(); }

    // Active abductions (the city+0x2A8 escort-controller list analog).
    const std::vector<Abduction>& abductions() const { return abductions_; }
    // The prisoner-choice writers (World weekly pass + the UI's
    // action picks) mutate the records in place.
    std::vector<Abduction>& abductions_mutable() { return abductions_; }

    // Reactive-combat channel (staged): a released
    // shot queues an under-fire event (T->vtbl+0x5C(A,4)); the end-of-tick
    // reaction pass hosts auto Shoot orders on the victim and nearby
    // same-side armed persons (ai_EngageTarget 0x6F7360 gates). Exposed so
    // the fire system / tests can inject attack events.
    void queue_under_fire(std::uint32_t attacker_index,
                          std::uint32_t victim_index) {
        if (under_fire_.size() < 256)
            under_fire_.push_back({attacker_index, victim_index});
    }

    // The defender classes of the two opposed rolls (public for the
    // pins). FireRoll 0x516860 (switch @0x5168B3): classes 17/19 (constable,
    // FBI junior) the ranged-dodge byte +0x72, 28/29/31 Stealth +0xB0, both
    // as (byte >> 3) + 1; everyone else (sergeants 18, FBI seniors 20,
    // accountants 26, lawyers 27, civilians...) rng & 3 + 1 (RNG tag 0x188).
    // Close combat 0x465150 (@0x4651EF): 17/19 (+0x70 >> 5) + 1, 28/29/31
    // (Stealth >> 3) + 1, everyone else rng & 3 + 1 (tag 0x155).
    // `command`: the target is his gang's command object, class 30, which both
    // jumptables (@0x5168B3, @0x4651D4) list under the default case (CLASS30-READERS).
    static int fire_defender_class(const Entity& target, IRng& rng, bool command = false);
    static int cc_defender_class(const Entity& target, IRng& rng, bool command = false);

    // ---- crew and group squad orders ----
    // The 0x48FF60 member loop + the 0x4D7B90 clone: `members1` (entity
    // index + 1) join the leader's squad and take a copy of his current
    // order, which they run goals-only. Members must be idle on-map persons
    // outside any squad (others are skipped — a short squad, never an abort).
    void form_squad(std::size_t leader_index,
                    const std::vector<std::uint32_t>& members1,
                    EntityStore& entities);
    // Gangster vt+0xD0 0x4C5F70: every member parked (no order, or order
    // kind 4 — the parking Stop of).
    bool squad_gathered(const Entity& leader) const;
    // 0x4DE030 v24: the actor's intimidation +0xB2 plus each live member's.
    static int squad_intimidation(const Entity& actor,
                                  const EntityStore& entities);
    // The 0x4DD1B0 danger check at the goal cell; true = proceed.
    bool squad_proceeds(const Entity& actor, const Order& o, std::uint16_t col,
                        std::uint16_t row, const EntityStore& entities) const;
    // byte_79D538[kind]: the squad tier (1, 2; 0 = untabled).
    static int order_tier(OrderKind k);

    // ---- area bound-box orders ---------
    // 0x5B8DC0's block-mode / cell-mode kinds.
    static bool area_block_kind(OrderKind k);
    static bool area_cell_kind(const Order& o);
    // The one-point record of an order issued without a picked area: its
    // destination block (block kinds) or cell (cell kinds); no-op otherwise.
    void seed_area(Order& o) const;
    // 0x4D8EA0: the per-kind area candidate test at fine cell (x,y) (may set
    // the master's order_flags |= 4 for an Extort on our own racket).
    // AREA-DOOR-PROBE / EXPLORE-DRAW: with `probe` set, cases 7 / 0xC / 0xF / 0x12 /
    // 0x13 run the 0x609CF0 door probe in full (CivilianDirector::site_gate, one draw
    // on `rng` when the front gate passes); null leaves the probe out (unit probes).
    bool area_candidate(const Entity& e, Order& o, int x, int y,
                        const MovementSystem* probe = nullptr, IRng* rng = nullptr);
    // 0x4D8950: the nearest candidate ring around the actor; false = none.
    bool nearest_area_cell(const Entity& e, Order& o, std::uint16_t& oc,
                           std::uint16_t& orow, const MovementSystem* probe = nullptr,
                           IRng* rng = nullptr);
    // 0x4D9280: a random walkable cell inside a set block of the area.
    bool random_area_point(const Order& o, MovementSystem& movement, IRng& rng,
                           int& oc, int& orow);

private:
    // GOCS v13 serialization entry points (core/sim/save_state.cpp): the
    // active order book — per-slot queues + executor scratch + the abduction
    // list — is part of the save. leg_active stays transient (movement legs
    // re-issue after the loader's rebind).
    friend bool save_world_state(const class World&, const std::string&,
                                 const std::string&, const struct SaveView*);
    friend bool load_world_state(class World&, const std::string&,
                                 const std::string&, struct SaveView*);
    struct Slot {
        std::uint32_t entity_index = 0;
        OrderQueue q;
        std::uint16_t anchor_col = 0, anchor_row = 0;   // spawn cell
        bool leg_active = false;   // a movement goto is in flight
        std::uint8_t fire_cooldown = 0;   // ticks until the next released shot
        std::uint16_t chase_col = 0xFFFF, chase_row = 0xFFFF;   // last pursue goal
        // chase_target's leg gave up on this order (the queue generation it was
        // set under): the pump fails the order on its next visit. One tick of
        // life; not saved.
        bool chase_gave_up = false;
        std::uint32_t chase_gave_up_gen = 0;
        std::uint8_t phase = 0;    // multi-stage executors (arrest: 0 chase, 1 escort)
        // Phase-machine scratch: Stop-goal waits (fuse arm/safety/serve
        // pauses), the kidnap ransom-hold countdown, the collect-sweep
        // served bitmask (25 block cells), and a re-scan counter.
        std::uint16_t wait_ticks = 0;
        std::uint16_t hold_ticks = 0;
        std::uint32_t served_mask = 0;
        std::uint8_t scan_count = 0;
        // The leader's queue generation the squad was last cloned
        // for (a new current order re-clones + re-gathers). Transient —
        // bind() re-anchors it, and the GOCS loader anchors it again on the
        // queues it commits, so a loaded squad keeps its loaded
        // latch.
        std::uint32_t squad_gen = 0;
        // (The W19-2 cc_wounds melee kill accumulator is retired — /
        // Retail assault 0x4D6060 and close combat 0x465C20 never
        // kill, and the field was never reset across orders.)
    };
    Slot* slot_for(std::size_t entity_index);
    const Slot* slot_for(std::size_t entity_index) const;
    // The queue and the executor scratch of one slot, emptied (what
    // clear() did before it took the squad links too; the squad's own code
    // empties a member's queue without taking him out of the squad).
    void reset_slot(Slot& s);
    // The entity store for the calls that get none (clear()). The
    // context's pointers are World's members: they are good while this
    // object stands where set_world() last saw it, and dangle after a World
    // has been moved (World::reanchor_systems sets them again at the next
    // tick). nullptr = no store to trust.
    EntityStore* live_store() const { return world_owner_ == this ? world_.store : nullptr; }
    // Take the man out of whatever squad he is in or leads.
    void dissolve_squad_links(std::size_t entity_index, EntityStore& entities);
    // An Export between its load and its unload carries cases
    // that exist nowhere else; give them back to the gang's depot.
    void refund_export_load(Slot& s);
    // Internals (order_system.cpp): the 0x4D7B90 clone, a member's
    // goals-only walk, the member tick (0x6F22D0) and the leader's
    // wait-forever Stop gate (0x4C3DD0 + the exec ph0/ph1 gate).
    void clone_to_squad(std::size_t leader_index, EntityStore& entities);
    bool squad_walk(Slot& s, const Entity& me, int tc, int tr,
                    MovementSystem& movement, int range);
    bool run_squad_member(Slot& s, Entity& e, MovementSystem& movement,
                          EntityStore& entities);
    bool hold_for_squad(Slot& s, Entity& e, const Order& o,
                        MovementSystem& movement, EntityStore& entities);
    // CrimeTime[kind] (Crime.xtx column 0, the order time the 0x4C8BB0
    // compiler loads into order+8); `stock` when no table is bound.
    int crime_time(OrderKind k, int stock) const {
        const auto row = static_cast<std::size_t>(k);
        if (crime_table_ && row < crime_table_->size())
            return (*crime_table_)[row].order_time;
        return stock;
    }

    const data::CrimeTable* crime_table_ = nullptr;
    std::vector<Slot> slots_;
    std::vector<RevealFlip> reveal_flips_;   // UX10-01(c) toast feed (transient)
    std::vector<std::int32_t> slot_of_;   // entity index -> slots_ index (-1)
    // Order-report watch: last seen OrderQueue::generation() per
    // slot (parallel to slots_). Transient — rebuilt at bind, and by the
    // GOCS loader over the queues it commits: a loaded in-flight
    // order files no second "starting" report.
    std::vector<std::uint32_t> gen_shadow_;
    OrderWorldContext world_;
    const OrderSystem* world_owner_ = nullptr;    // `this` at set_world()
    std::vector<NewsEvent> news_events_;          // (GOCS v53)
    std::vector<NewsEvent> news_closed_events_;   // (GOCS v53)
    void book_lot_news(std::uint8_t type, const Cell& c, int gang);
    std::vector<OrderFeedback> feedback_;
    std::vector<OrderFeedback> audio_feedback_;   // wave-17 lane (transient)
    std::vector<ExchangeOutcome> exchanges_;      // collect serve outcomes
    std::vector<ShotRelease> released_shots_;     // Feed (transient)
    std::vector<EmployPoliceBark> employ_police_barks_;   // V2.2 (transient)
    void push_employ_police_bark(std::size_t lawyer, const Entity& e, std::uint8_t first,
                                 std::uint8_t second);
    std::vector<OrderResult> result_log_;         // (GOCS v45)
    std::vector<SeenRival> seen_rival_log_;       // B24 (GOCS v58)
    std::vector<BuyBookEntry> buy_book_;          // AI-BUY-SETTLE (GOCS v95)
    // 0x672540 records {done, count, phase, tick, thresh, x, y}.
    struct FightEmitter {
        bool done = false;
        int count = 0, phase = 0, tick = 0, thresh = 8;
        std::uint16_t col = 0, row = 0;
        std::int8_t sub_x = 48, sub_y = 48;
    };
    std::vector<FightEmitter> fight_emitters_;    // transient (presentation)
    std::vector<CombatSoundCue> combat_cues_;     // transient feed
    // Streams 0x181..0x183 of the emitter rolls: a dedicated generator so
    // the audio-only machine never draws on the sim stream.
    Msvc1998Rng emitter_rng_{0x181u};
    std::vector<EndedOrder> ended_orders_;
    void push_combat_cue(std::uint8_t category, const Entity& actor,
                         std::size_t actor_index, bool bark) {
        if (combat_cues_.size() >= 256) return;
        CombatSoundCue c;
        c.category = category;
        c.anim_set = actor.anim_set;
        c.bark = bark;
        c.gang = static_cast<std::int8_t>(actor.gang);
        c.actor_index1 = static_cast<std::uint32_t>(actor_index) + 1;
        c.col = actor.fine_col;
        c.row = actor.fine_row;
        c.sub_x = actor.sub_x;
        c.sub_y = actor.sub_y;
        combat_cues_.push_back(c);
    }
    void step_fight_emitters();

    // ---- goal 13, close combat (order_bout.cpp) ----------
    bool close_combat_ = true;
    // Without both tables a pick could never land: the one-roll path runs.
    bool bout_ready() const { return close_combat_ && world_.cart && world_.combat; }
    std::vector<BoutRecord> bouts_;              // sorted by self; GOCS v60
    std::vector<std::uint32_t> bout_order_scratch_;
    std::uint32_t bout_cap_hits_ = 0;   // transient
    BoutRecord* bout_of(std::size_t i);
    const BoutRecord* bout_of(std::size_t i) const;
    BoutTables bout_tables(const MovementSystem& m) const;
    void bout_refresh(std::size_t i, MovementSystem& movement, IRng& rng);
    void bout_push(std::size_t i, std::uint32_t opp1, int word_facing, MovementSystem& movement,
                   IRng& rng);
    void bout_erase(std::size_t i, MovementSystem& movement);
    void bout_pop(std::size_t i, MovementSystem& movement, IRng& rng);
    void bout_beaten_react(std::size_t i, MovementSystem& movement, IRng& rng);
    void bout_notify13(std::size_t rx, std::size_t tx);
    void bout_notify19(std::size_t rx, MovementSystem& movement, IRng& rng);
    void bout_self_end(std::size_t i, MovementSystem& movement, IRng& rng);
    void bout_sidestep(BoutRecord& r, IRng& rng);
    std::uint32_t bout_retarget(std::uint32_t leader1) const;
    bool bout_side_matches(std::size_t self, std::size_t other) const;
    std::uint32_t bout_head_of(std::uint32_t index1) const;
    void bout_brawl(std::size_t self, std::uint32_t head1, MovementSystem& movement, IRng& rng);
    int bout_target_reacts(std::size_t target, std::size_t attacker, MovementSystem& movement,
                           IRng& rng);
    void bout_update(std::size_t i, MovementSystem& movement, IRng& rng);
    void tick_bouts(MovementSystem& movement, IRng& rng);
    bool execute_assault_bout(Slot& s, Entity& e, Order& o, MovementSystem& movement,
                              EntityStore& entities, IRng& rng);
    std::vector<ImpactPuff> impact_puffs_;        // (transient)
    // (victim, shooter) flee notifies queued by release_shot.
    std::vector<std::pair<std::size_t, std::size_t>> flee_requests_;
    bool choreo_heavy_ = false;   // The person-update alternator
    bool person_update_ = true;   // S32: the exec gate (set_person_update)
    // One person update of the flee (0x5D2740 case 5) and
    // burning (case 9) goals + the puff ageing.
    void tick_choreography(EntityStore& entities, MovementSystem& movement, IRng& rng);
    std::vector<Abduction> abductions_;
    // Under-fire events queued during the tick (attacker, victim entity
    // indices); drained by apply_reactions at the end of the tick.
    std::vector<std::pair<std::uint32_t, std::uint32_t>> under_fire_;
    int tick_scale_ = 1;   // current tick's fast-forward scale (cadence step)
    // Saturating cadence decrement: returns true while still cooling down.
    bool cooling(std::uint8_t& cd) const {
        if (cd == 0) return false;
        cd = static_cast<std::uint8_t>(cd > tick_scale_ ? cd - tick_scale_ : 0);
        return true;
    }
    // Stop-goal wait counter (goal type 4 pauses: fuse arm, safety, serve).
    bool waiting(std::uint16_t& w) const {
        if (w == 0) return false;
        w = static_cast<std::uint16_t>(w > tick_scale_ ? w - tick_scale_ : 0);
        return true;
    }

    // Extortion attempt at the order's dest cell (Person_ExtortBusinessAtTile
    // 0x4DD9C0 port over modeled inputs). Returns true when the racket flips.
    // Success shakes the till down into the extorter's carry; failure files
    // an extortion crime event.
    bool execute_extort(std::size_t perp_index, EntityStore& entities,
                        const Order& o, IRng& rng);
    // The Ambush exec 0x4D2840 (random area points; bit-8 wait).
    bool execute_ambush(Slot& s, Entity& e, Order& o, MovementSystem& movement,
                        EntityStore& entities, IRng& rng);
    // The Extort exec 0x4D0B10 — the cell-area machine around the
    // 0x4DD9C0 roll above (nearest candidate, danger check, the
    // CrimeTime[0x12] dwell, next building; done when none is left).
    bool execute_extort_area(Slot& s, Entity& e, Order& o,
                             MovementSystem& movement, EntityStore& entities,
                             IRng& rng);
    // The week the cell order-flag words were last cleared (reduction:
    // cleared at each week change). Serialized in GOCS v40 (b).
    std::uint32_t flags_week_ = 0;
    // Kill order (0x1A): chase the target and fire via the combat resolver.
    // Returns true when the order is finished (target dead or unresolvable).
    bool execute_kill(Slot& s, Entity& e, Order& o, MovementSystem& movement,
                      EntityStore& entities, IRng& rng);
    // The pursuit goal's search phase (0x5DF4C0 L221-L279, the twin of
    // 0x5DE990 L217-L269 a gang hunter runs) for a
    // Kill in kOrderPhaseKillSearch; true when the order is over.
    bool kill_search(Slot& s, Entity& e, Order& o, const Entity& target,
                     MovementSystem& movement, const EntityStore& entities);
    // 0x4E2130: the search's next walk point from (col, row, sub) toward `man` (null =
    // the nearest bar not yet picked, 0x60B950 on the order's bitmap).
    void kill_search_point(const Entity& e, int col, int row, int sub_x, int sub_y,
                           const Entity* man, Order& o, const MovementSystem& movement,
                           int& pc, int& pr) const;
    // 0x4E1F00: the ask at a bar (0, 1 a closer point, 2 his cell).
    int kill_search_ask(const Entity& e, int col, int row, const Entity& man,
                        const EntityStore& entities) const;
    // Enter-building ambush resolver (0x665A90): an intruder
    // with a violent order striking a target INSIDE a building, with his live
    // +0x114 party, fights the building's defending occupants (police +
    // hostile-stance rival gangsters) head against head until a side is
    // empty. KILL-PARTY-PICKUP: a head who falls hands his order and team to
    // his first live man (hand_over_team). The order is at the strike phase
    // (kOrderPhaseKillStrike, retail's phase 4) when called; whoever holds it
    // at the end strikes on his next exec. True = the intruder fell (his order
    // is over); false = he stands and strikes next.
    bool resolve_enter_building(Slot& s, Entity& e, Order& o, Entity& target,
                                EntityStore& entities, IRng& rng);
    // KILL-PARTY-PICKUP: the team arm of a head's vt+0x30 (class 31 0x496FF0,
    // class 28 0x4C7700): his first live +0x114 man takes a copy of his order
    // queue (0x4C8450) and the rest of the team. Returns the heir's entity
    // index (SIZE_MAX = none); `promoted` = a hood re-made a class-28 head.
    // SQUAD-HEAD-FALL: every death site that runs a person's vt+0x30 calls it
    // (the entry, the street fire, the strike, the burning run, the fire tick).
    std::size_t hand_over_team(std::size_t dead_index, EntityStore& entities,
                               bool* promoted);
    // KILL-PARTY-PICKUP: 0x4D6E40 phase 4 (@0x4D7947): the strike 0x4E0220 on the
    // target, then phase 2's cascade at 200 and done. Always true.
    bool kill_strike(Slot& s, Entity& e, Order& o, Entity& target,
                     std::uint32_t target_index1, EntityStore& entities, IRng& rng);
    // Arrest escort (0x20): chase the wanted target, cuff on contact, walk
    // them back to the station (the officer's anchor), custody insert.
    bool execute_arrest(Slot& s, Entity& e, const Order& o,
                        MovementSystem& movement, EntityStore& entities, IRng& rng);
    // Shared pursuit leg: (re)path toward the target until within
    // `stop_range` cells. Returns true when in range.
    // DOOR-ANCHOR-B: the business execs' approach (raid 0x4D2250, smash 0x4D3290,
    // torch 0x4D3AB0, bomb 0x4D2950, intimidate-site 0x4D1200): phase 0 converts the dest
    // with 0x607530 and hands that point to 0x4C5810 (car or walk); phase 1, once the goals
    // are spent, tests 0x609F40 (the door scan again, its draws) && 0x40764E (0x4DD1B0, the
    // danger check at the dest). Returns 0 while travelling, 1 when the tests pass, -1 when
    // they fail (the caller reports and ends the order), -2 when the dest has no door (the
    // caller keeps its own approach).
    // `arm`: kLegRaid (no police test), kLegWalkIn (!0x4C6A10 at the dest), kLegThrow (the
    // throw arms: 0x60B5C0's street point; phase 1 waits Stop(0, 166) while 0x4C6A10 holds
    // at his own position, and tests nothing else).
    enum : int { kLegRaid = 0, kLegWalkIn = 1, kLegThrow = 2 };
    int business_door_leg(Slot& s, Entity& e, Order& o, MovementSystem& movement,
                          EntityStore& entities, IRng& rng, int arm);
    bool chase_target(Slot& s, const Entity& me, const Entity& target,
                      MovementSystem& movement, int stop_range);
    // Resolve an order's person target (index handle first, then id).
    Entity* find_target(const Order& o, EntityStore& entities,
                        std::uint32_t* index1 = nullptr);

    // ---- fire-path shared pieces (reactive-combat wave) --------------------
    static bool is_police_tag(const Entity& e) {
        return e.raw_tag >= 17 && e.raw_tag <= 20;
    }
    // Shooter resolution: weapon id + chase range + release cadence + attack
    // class. Police fire with their +0x73 stat weapon and +0x71 skill
    // (PoliceUnit_Update case 3); hoods draw from the gang armory (the
    // staged stand-in for the carried-weapon byte +0xC4).
    struct ShooterKit {
        int weapon = 9;
        int chase = 1;
        int cadence = 12;
        int atk_class = 1;
    };
    ShooterKit shooter_kit(const Entity& e) const;
    // Grid LOS between two entities (los_ClearLine 0x609200); clear when no
    // grid is bound (pure-logic tests).
    bool los_between(const Entity& a, const Entity& b) const;
    // The armed gate of ai_EngageTarget 0x6F7360 (weapon class 1/2/3/9/10):
    // returns the weapon a reactor would return fire with, 0 = unarmed.
    int armed_weapon(const Entity& e) const;
    // One released shot through the ported fire formula: queues the
    // under-fire notify (spec §3.2 line 1), rolls defender class + shot,
    // books the kill (death action + murder crime). True when target dies.
    bool release_shot(Slot& s, Entity& e, const ShooterKit& kit,
                      Entity& target, std::uint32_t target_index1,
                      EntityStore& entities, IRng& rng);
    // End-of-tick reaction pass (0x4C8520 staged): victim + nearby same-side
    // armed persons host auto Shoot orders against the attacker.
    void apply_reactions(EntityStore& entities);
    // Violence family (A3): person-directed.
    bool execute_shoot(Slot& s, Entity& e, const Order& o,
                       MovementSystem& movement, EntityStore& entities,
                       IRng& rng, bool chase);
    // Assault (0x18, non-lethal — 0x4D6060) — close-combat pursuit +
    // swing exchange; a landed beating cows the victim, never kills.
    bool execute_assault(Slot& s, Entity& e, const Order& o,
                         MovementSystem& movement, EntityStore& entities,
                         IRng& rng);
    // Intimidate (0x13, exec 0x4D1200) — the person-target and site-target
    // machines; both resolve through the 0x4DE030 roll.
    bool execute_intimidate(Slot& s, Entity& e, Order& o,
                            MovementSystem& movement, EntityStore& entities,
                            IRng& rng);
    // The 0x4DE030 roll + class outcome table against one victim: a person
    // (its entity index + 1) or, for the class-15 keeper, the shop's master
    // cell (`keeper`). `cls` is the victim class byte (+0x0A).
    // Returns the roll's result (true = 1: an effect landed, the
    // post-success CrimeTime[0x13] wait follows; false = resisted / no
    // effect class).
    bool resolve_intimidation(Slot& s, Entity& e, const Order& o, int cls,
                              std::uint32_t person_index1, Cell* keeper,
                              EntityStore& entities, IRng& rng);
    // Kidnap (0x14) — the six-phase escort-controller machine (12 §0x4D45B0).
    bool execute_kidnap(Slot& s, Entity& e, Order& o,
                        MovementSystem& movement, EntityStore& entities,
                        IRng& rng);
    bool execute_tail(Slot& s, Entity& e, const Order& o,
                      MovementSystem& movement, EntityStore& entities);
    bool execute_guard(Slot& s, Entity& e, const Order& o, MovementSystem& movement,
                       IRng& rng);
    // A police station post's squad order. The former
    // (World::police_form_details, 0x574DF0) gives the head a kind-0x1E order
    // at the door point and names him in target_index1 (head + 1); his men
    // hold copies naming him (kind 0x1E while a walk is handed to them, Stand
    // between). Gate: a police person (tags 17..20) whose order names a head.
    // Every other GuardPosition keeps execute_guard.
    static bool police_post_order(const Entity& e, const Order& o);
    // The head runs the squad's guard tick 0x747290; a man runs the goals he
    // was handed (the walk), then stands (kind 4, C13 s3).
    void execute_police_post(Slot& s, Entity& e, Order& o, MovementSystem& movement,
                             EntityStore& entities, IRng& rng);
    // The men of a post head: every slot whose current order is a police
    // post order naming him (built once per tick; not saved, derived).
    void police_post_men(std::size_t head, const EntityStore& entities,
                         std::vector<std::uint32_t>& out);
    // 0x744FE0 (squad vt+0xD0) for a post: every man has no order or a Stand.
    bool police_post_idle(std::size_t head, const EntityStore& entities);
    // 0x747F90 (squad vt+0xC8): each man takes the head's order. With a walk
    // (0x744A70 built a route) his copy's leg ends are rolled through 0x562990
    // (0x565F00); with none he stands.
    void police_post_hand_off(std::size_t head, const Order& o, bool walk,
                              MovementSystem& movement, EntityStore& entities, IRng& rng);
    std::vector<std::pair<std::uint32_t, std::uint32_t>> post_men_;   // (head, man)
    bool post_men_built_ = false;
    // Business sabotage (raid/smash-up) at the destination cell.
    bool execute_sabotage(Slot& s, Entity& e, Order& o,
                          MovementSystem& movement, EntityStore& entities,
                          IRng& rng);
    // Bomb (0x19): the two machines selected by flags bit2 bit2
    // SET walks in and plants a resting 166-tick kind-3 projectile, bit2
    // CLEAR pushes the person Throw goal (a flying bomb from outside).
    bool execute_bomb(Slot& s, Entity& e, Order& o, MovementSystem& movement,
                      EntityStore& entities, IRng& rng);
    // Torch (0x1C): bit2 SET enters and plants the molotov (projectile kind
    // 0), bit2 CLEAR throws it (Throw goal mode 0).
    bool execute_torch(Slot& s, Entity& e, Order& o, MovementSystem& movement,
                       EntityStore& entities, IRng& rng);
    // The person Throw goal (type 8: push 0x5659F0 via T:0x405C5E,
    // tick 0x6F22D0 case 8). The anim frame (+0x0F, kept in s.hold_ticks)
    // advances by the tickScale; at frame 8 the goal releases a TARGETED
    // projectile (0x721AC0 via spawn_thrown_projectile) from the thrower to
    // the order's site when it lies > 30 fine units off on an axis. Returns
    // true on the release tick. Callers zero s.hold_ticks on the push.
    bool run_throw_goal(Slot& s, const Entity& e, const Order& o, int kind,
                        bool armed);
    // Bribe person (0x11) phase machine with the resolved favour-sum roll.
    bool execute_bribe(Slot& s, Entity& e, Order& o, MovementSystem& movement,
                       EntityStore& entities, IRng& rng);
    // EMPLOY-POLICE-AREA: the lawyer's Employ Police order on a block area
    // (0x75FFF0 with 0x75E0E0's officer search, 0x7607C0 / 0x760690, and the
    // squad's consent 0x74A090). Never completes by itself (retail sets no
    // done bit); false only when the area has no set block.
    bool execute_employ_police_area(Slot& s, Entity& e, Order& o,
                                    MovementSystem& movement,
                                    EntityStore& entities, IRng& rng);
    // 0x760560: a random block of the area, then a random cell of it that
    // passes 0x606700(1) (the pavement). false = no such cell.
    bool employ_police_point(const Order& o, IRng& rng, int& oc, int& orow) const;
    // 0x7607C0 over 0x760690: the officer the lawyer `e` of gang g asks, the
    // ring search from his cell out to radius 9. SIZE_MAX = none.
    std::size_t employ_police_search(const Entity& e, int g,
                                     const EntityStore& entities) const;
    // / S16: an AI lawyer's kind-41 bribe of the police chief (0x75F940).
    bool execute_chief_bribe(Slot& s, Entity& e, Order& o, MovementSystem& movement);
    // Collect protection (0x07) phase machine: walk the block, serve cells.
    bool execute_collect(Slot& s, Entity& e, Order& o, MovementSystem& movement,
                         EntityStore& entities, IRng& rng);
    // Watch/scout (0x0C kind 12 — PersonGoal_WatchScoutStep 0x4CE760 case 3):
    // walk the destination block through the per-order visited plane
    // (order+0x38 BitGrid; recode: Slot::served_mask over the 25 block
    // cells), watch-step waits, the reveal pair per step (own cell +
    // the 0x4C63E0 block-centre prominence/skill check).
    bool execute_explore(Slot& s, Entity& e, Order& o, MovementSystem& movement,
                         EntityStore& entities, IRng& rng);
    // The HQ doors the current scout has stood at (the order+0x38 plane),
    // read by the Explore arm of area_candidate during his candidate search.
    std::uint32_t explore_skip_ = 0;
    // Writer 1 — the reveal's occupier-identity rider: a
    // building revealed to gang g names its INSTALLED occupier (the
    // recode's tag-28 runner binding; retail marks types 28/30 inside the
    // cell-reveal vt+0x94). Own-gang knowledge is implied by
    // Entity::identity_known_to, so this only matters on rival reveals.
    void mark_occupier_identity(const Cell* c, int gang) {
        if (!world_.store || !c || gang < 0 || gang > 3 ||
            c->runner_entity == 0)
            return;
        auto& all = world_.store->all_mutable();
        const std::size_t ri = static_cast<std::size_t>(c->runner_entity - 1);
        if (ri >= all.size()) return;
        Entity& r = all[ri];
        if (r.kind == EntityKind::Person && r.gang != gang)
            r.identity_known_mask |= static_cast<std::uint8_t>(
                1u << static_cast<unsigned>(gang));
    }
    // W1/W2 shared writer body with the UX10-01(c) flip watch: reveal
    // (fc,fr)'s master to `gang`, queueing a RevealFlip when the bit was
    // NEWLY set. The pre-test mirrors reveal_cell_to_gang's own master
    // resolve; the queue is presentation-side only (no sim state, no
    // stream lines — anchor streams unaffected).
    const Cell* reveal_tracked(std::uint32_t fc, std::uint32_t fr, int gang) {
        if (!world_.grid || gang < 0 || gang > 3) return nullptr;
        const Cell* pre = world_.grid->at(fc, fr);
        if (pre && (pre->master_col != 0xFFFF || pre->master_row != 0xFFFF))
            pre = world_.grid->at(pre->master_col, pre->master_row);
        const bool was_known = pre && pre->known_to(gang);
        Cell* c = reveal_cell_to_gang(*world_.grid, fc, fr, gang);
        if (c && !was_known && reveal_flips_.size() < 64)
            reveal_flips_.push_back(
                {c->fine_col, c->fine_row, static_cast<std::int8_t>(gang)});
        return c;
    }
    // Arrival writer (Person_RevealCellOnArrival 0x4DD1B0, thunked
    // from all 17 goal/arrival handlers): a gang person completing a
    // movement leg into a building/business cell reveals it to HIS gang
    // (+ the occupier-identity rider above).
    void reveal_arrival(const Entity& e, std::uint32_t fc, std::uint32_t fr) {
        if (world_.grid && e.gang >= 0)
            mark_occupier_identity(reveal_tracked(fc, fr, e.gang), e.gang);
    }
    // Recruit (0x0F, exec 0x4CF0A0 — the UX8-01/SG8-03 adjudication): walk
    // to the destination and hire against the local pool (offer roll + wage
    // gate), or poach a targeted person into the gang.
    bool execute_recruit(Slot& s, Entity& e, Order& o,
                         MovementSystem& movement, EntityStore& entities,
                         IRng& rng);
    // Export goods (0x1F, exec 0x4CB340): truck a load of contraband from
    // the staged source building to the gang depot's sale pool.
    bool execute_export(Slot& s, Entity& e, Order& o,
                        MovementSystem& movement, EntityStore& entities,
                        IRng& rng);
    // Shared executor travel leg toward a (possibly sealed) building cell:
    // step-out + driving hook + walk. True = standing within 1 cell.
    bool travel_leg(Slot& s, Entity& e, std::uint16_t dc, std::uint16_t dr,
                    MovementSystem& movement, EntityStore& entities);
    // `fc`/`fr` (optional) = the exchange counter cell for the audio lane's
    // counterpart-voiced refusal barks (OrderFeedback doc). The audio copy
    // rides every push so the frame consumer misses no row (wave-17).
    void push_feedback(std::uint32_t entity_index, OrderKind kind, int reason,
                       std::uint16_t fc = 0xFFFF, std::uint16_t fr = 0xFFFF) {
        if (feedback_.size() < 256)
            feedback_.push_back({entity_index, kind, reason, fc, fr});
        if (audio_feedback_.size() < 64)
            audio_feedback_.push_back({entity_index, kind, reason, fc, fr});
    }
    void push_exchange(std::uint32_t entity_index, OrderKind kind, bool refused,
                       std::uint16_t fc, std::uint16_t fr) {
        if (exchanges_.size() < 64)
            exchanges_.push_back({entity_index, kind, refused, fc, fr});
    }
    // ---- telegram producers ----------------------------------
    // Producer sites push bare raw events; World::run_telegram_builders
    // resolves the reporter entity (gang / position / identity) and applies
    // the human-inbox + generation-mute gates at build time.
    void telegram_event(TelegramKind kind, std::uint32_t reporter_index1,
                        std::uint8_t order_kind = 0) {
        if (!world_.telegrams) return;
        TelegramRawEvent ev;
        ev.kind = kind;
        ev.reporter_index1 = reporter_index1;
        ev.order_kind = order_kind;
        world_.telegrams->push_raw(ev);
    }
    // The starting/completed/failed/waiting family skips auto-issued hosts
    // (retail reactions ride the current order's GOAL stack — no new order,
    // no report; police escorts are auto too).
    static bool telegram_order_reportable(const Order& o) {
        return (o.flags & kOrderAutoIssued) == 0;
    }
    // Business-acquisition family: settle-at-
    // arrival ports of the exec + scheduler-sweep pairs.
    void settle_buy(std::size_t buyer_index, EntityStore& entities, const Order& o);
    void settle_run(std::size_t runner_index, EntityStore& entities, const Order& o);
    void settle_deliver(Entity& e, EntityStore& entities, const Order& o);
    void settle_setup(std::size_t builder_index, EntityStore& entities,
                      const Order& o);
    void apply_protection_level(Entity& e, const Order& o);
};

}  // namespace goc::core
