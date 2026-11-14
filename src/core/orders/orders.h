// Unit order model — port of the order record semantics from
// The 42-value kind enum (OrderTarget+12),
// the serialized flag bits (OTGT+8) and the per-person queue contract
// (current at person+0x54, pending at +0x88, pop-front on completion).
// Execution behaviors land incrementally; GoTo/Patrol/ReturnToBase/Stand are
// live (they drive the movement core), the rest are queued as data.
#pragma once

#include <cstdint>
#include <deque>
#include <optional>
#include <string>
#include <vector>

namespace goc::core {

// Kind 0x0F is RECRUIT (UX8-01/SG8-03 adjudication, this wave): the early
// port carried the "Combat at destination" reading, but
// the retail exec 0x4CF0A0 is the recruiting machine end to end — its hire
// arm filters tag-26/27/29 CIVILIANS (faction 15 at +0x84), rolls the offer
// (candidate fear-of-gang via content_get_gang_fear 0x5A2AB0 + loyalty vs
// recruiter +0x80/2 + 128), inserts hires into the gang recruit pool
// (+0x27C, the list with the 5->2 MRU trim), removes them from
// the city "people up for recruitment" list (+0x124) and plays the
// Offer/OkNormal/NoRecruit set. Status
// 0xF = "Recruiting", kind 15 = Recruiting, OrderFailed canonical
// 0xF = recruit — no combat anywhere in the function body.
enum class OrderKind : std::uint8_t {
    GoTo = 0x00, GuardLocation = 0x01, RunBusiness = 0x02, Shoot = 0x03,
    Stand = 0x04, AdjustProtection = 0x05, BuyPremises = 0x06,
    CollectProtection = 0x07, DeliverMoney = 0x08, SetUpBusiness = 0x09,
    Explore = 0x0C, WorkAtBusiness = 0x0D, Patrol = 0x0E,
    Recruit = 0x0F, ReturnToBase = 0x10, BribePerson = 0x11,
    ExtortBusiness = 0x12, IntimidatePerson = 0x13, Kidnap = 0x14,
    Raid = 0x15, Meeting = 0x16, Ambush = 0x17, AssaultPerson = 0x18,
    BombBusiness = 0x19, KillPerson = 0x1A, SmashUpBusiness = 0x1B,
    TorchBusiness = 0x1C, TailPerson = 0x1D, GuardPosition = 0x1E,
    ExportGoods = 0x1F, ArrestEscort = 0x20,
    Audit = 0x24, EvadeTax = 0x25, EmployPolice = 0x26, GoStraight = 0x27,
    RunForOffice = 0x28, BribeOfficial = 0x29, WithdrawCampaign = 0x2A,
    ResumeCrime = 0x2B,
};

const char* order_name(OrderKind k);

// Serialized flag bits (spec §1.3). Bits 10-14 hold the executor PHASE
// (12_orders_net_sweep: `(flags & 0x7C00) >> 10`, written as
// `flags = flags & 0xFFFF83FF | (phase << 10)` by every multi-phase exec).
enum OrderFlags : std::uint16_t {
    kOrderDone = 1u << 0,
    kOrderAggressive = 1u << 1,
    kOrderAreaSmall = 1u << 2,
    kOrderRouteAlt = 1u << 3,
    kOrderPlanned = 1u << 4,
    kOrderReport = 1u << 5,
    kOrderAutoIssued = 1u << 7,
    kOrderNoDistract = 1u << 8,
    kOrderWeeklyRepeat = 1u << 9,
    kOrderPhaseMask = 0x7C00,   // bits 10-14: exec phase machine state
};

// Order-refusal reason codes (PlayOrderRefusedSpeech 0x5BBEE0):
// resource refusals -1..-12 mapped to the Samples\{Male|Female}\*.wav barks.
// Exposed on the order feedback so the audio layer can voice them.
enum OrderRefusal : int {
    kRefusalNone = 0,
    kRefusalNotEnoughTime = -1,
    kRefusalNotEnoughPeople = -2,
    kRefusalNotEnoughCarsAlt = -3,   // second "NotEnoughCars" string copy
    kRefusalNotEnoughCars = -5,
    kRefusalNotEnoughBombs = -6,
    kRefusalNotEnoughMoney = -7,
    kRefusalNotEnoughLand = -8,
    kRefusalOnlyThisMuch = -10,
    kRefusalCrimesPending = -11,
    kRefusalNotEnoughGuns = -12,
};

// Order feedback record (Msg_OrderFailed 0x481290 + the refusal barks):
// consumed by the UI/audio layer after each tick (public surface only).
struct OrderFeedback {
    std::uint32_t entity_index = 0;
    OrderKind kind = OrderKind::Stand;
    int reason = kRefusalNone;   // OrderRefusal, or 0 = plain order-failed
    // Exchange cell for the refusal-branch barks (wave-17):
    // the business-exchange executors fill their counter cell so the
    // counterpart's NotPaying line is voiced (and gendered) AT the
    // business, matching the racket-flip sweep's owner convention.
    // 0xFFFF = no cell (person-target / self-voiced fails).
    std::uint16_t fc = 0xFFFF, fr = 0xFFFF;
};

// The order-target bitmap — retail's 16-byte
// {u8* bits; u32 w; u32 h; u32 bytes} (ctor 0x411C90: bytes =
// ((w*h - 1) >> 3) + 1), bit index w*y + x, MSB-first (128 >> (i & 7)).
// test 0x411D30 / set 0x411E80 (bounds-checked) / popcount 0x4125C0.
struct OrderArea {
    std::uint16_t w = 0, h = 0;
    std::vector<std::uint8_t> bits;
    void resize(std::uint16_t nw, std::uint16_t nh) {
        w = nw;
        h = nh;
        const std::size_t n = static_cast<std::size_t>(w) * h;
        bits.assign(n ? ((n - 1) >> 3) + 1 : 0, 0);
    }
    bool empty() const { return bits.empty(); }
    bool test(int x, int y) const {
        if (x < 0 || y < 0 || x >= w || y >= h) return false;
        const std::size_t i = static_cast<std::size_t>(y) * w + static_cast<std::size_t>(x);
        return (i >> 3) < bits.size() && (bits[i >> 3] & (0x80u >> (i & 7))) != 0;
    }
    void set(int x, int y) {
        if (x < 0 || y < 0 || x >= w || y >= h) return;
        const std::size_t i = static_cast<std::size_t>(y) * w + static_cast<std::size_t>(x);
        if ((i >> 3) < bits.size())
            bits[i >> 3] = static_cast<std::uint8_t>(bits[i >> 3] | (0x80u >> (i & 7)));
    }
    // 0x411E80's clear twin (bounds-checked).
    void clear_bit(int x, int y) {
        if (x < 0 || y < 0 || x >= w || y >= h) return;
        const std::size_t i = static_cast<std::size_t>(y) * w + static_cast<std::size_t>(x);
        if ((i >> 3) < bits.size())
            bits[i >> 3] = static_cast<std::uint8_t>(bits[i >> 3] & ~(0x80u >> (i & 7)));
    }
    int count() const {
        int n = 0;
        for (const std::uint8_t b : bits)
            for (unsigned v = b; v; v &= v - 1) ++n;
        return n;
    }
};

struct Order {
    OrderKind kind = OrderKind::Stand;
    std::uint16_t flags = 0;
    // Destination (fine cell + sub offsets); 0xFFFF col = none (spec: a GoTo
    // with dest 0xFFFF completes immediately).
    std::uint16_t dest_col = 0xFFFF;
    std::uint16_t dest_row = 0xFFFF;
    std::int8_t dest_sub_x = 48;
    std::int8_t dest_sub_y = 48;
    std::uint32_t target_id = 0;   // OTGT+24 target (re-acquired by id)
    // Engine-internal handle: entity INDEX + 1 (0 = unset). Stock ids collide
    // across sections 5/15, so in-process orders address by index.
    std::uint32_t target_index1 = 0;
    std::int32_t money = 0;        // +28 (price/amount/level by kind)
    std::uint8_t crew = 1;         // +13 crew size
    // Patrol anchor radius in cells — the fallback for a Patrol that carries
    // neither a beat (Entity::patrol_area) nor an area (below).
    std::uint8_t patrol_radius = 4;
    // Blob A (OTGT+0x24). Block kinds (5/7/0xC/0xE/0x17/0x26)
    // hold a 40x32 block bitmap, cell kinds (0x12; 0xF/0x13 without a
    // person) the raw 200x160 cell selection (0x5B8DC0). Empty = not
    // picked: OrderSystem::seed_area records the destination point.
    // Serialized in the GOCS v40 tail (b).
    OrderArea area;
    // SetUpBusiness payload (OTGT+68/+69): mode 3 =
    // build legal on a lot, 2 = convert a front to an illegal premises;
    // bkind = the economics/illegal type row.
    std::uint8_t setup_mode = 3;
    std::uint8_t bkind = 0;

    // Exec phase machine state, stored in flags bits 10-14 exactly like the
    // original OTGT (phase 0 = regroup/approach for every multi-phase exec).
    std::uint8_t phase() const {
        return static_cast<std::uint8_t>((flags & kOrderPhaseMask) >> 10);
    }
    void set_phase(std::uint8_t p) {
        flags = static_cast<std::uint16_t>((flags & ~kOrderPhaseMask) |
                                           ((p & 0x1Fu) << 10));
    }
};

// Per-person order queue (current + pending; pop-front on completion).
class OrderQueue {
public:
    bool has_current() const { return current_.has_value(); }
    const Order* current() const { return current_ ? &*current_ : nullptr; }
    Order* current_mutable() { return current_ ? &*current_ : nullptr; }

    // Assign appends; the first order becomes current immediately.
    void assign(const Order& o) {
        if (!current_) { current_ = o; ++generation_; }
        else pending_.push_back(o);
    }
    // Reactive goal push (ai_EngageTarget 0x6F7360): the bare host order for
    // a reactive Shoot goal becomes current at once; the interrupted order
    // resumes when it completes (the original pushes the Shoot goal ON TOP
    // of the current order's goal stack — same net contract).
    void preempt(const Order& o) {
        if (current_) pending_.push_front(*current_);
        current_ = o;
        ++generation_;
    }
    // Person_SetOrder 0x4C8A70 — the new order takes the current
    // slot outright (0x4C8940 abandons the old one); the booked pending
    // list is not touched.
    void replace_current(const Order& o) {
        current_ = o;
        ++generation_;
    }
    // Completion pops the next pending order into current (spec 0x4C5D70).
    void complete_current() {
        if (pending_.empty()) {
            current_.reset();
        } else {
            current_ = pending_.front();
            pending_.pop_front();
        }
        ++generation_;
    }
    void clear() { current_.reset(); pending_.clear(); ++generation_; }
    std::size_t pending_count() const { return pending_.size(); }
    // Read-only pending walk (GOCS v13 order-book serialization; replay via
    // assign() reconstructs current+pending exactly).
    const std::deque<Order>& pending() const { return pending_; }
    // GOCS v40 (b) loader: the pending orders' areas are restored in place.
    std::deque<Order>& pending_mutable() { return pending_; }
    // Current-order generation: bumps whenever the CURRENT slot changes
    // (assign-when-idle / preempt / completion pop / clear). Transient —
    // never serialized; the order-report watch diffs it per tick
    // to place the retail starting/completed builders without hooking the
    // ~40 complete_current() sites.
    std::uint32_t generation() const { return generation_; }

private:
    std::optional<Order> current_;
    std::deque<Order> pending_;
    std::uint32_t generation_ = 0;
};

}  // namespace goc::core
