// The retail telegram builder family (Msg_* 0x480360..0x481860)
// and the inbox+146..151 GENERATION-side mute bytes. The twelve builders
// construct the "From/Location/Message" record the reader displays; a muted
// slot skips the BUILD entirely (nothing stored — unlike the display mutes
// +140..143 the v0.13.50 reader already carries). Producer sites (the sim
// events that fired the retail thunks 0x401F3C/0x409070/…) push raw events
// into this feed; World::run_telegram_builders composes them per retail,
// applying the mute gate at build time.
//
// SP note: retail keeps one inbox per gang and every builder
// gates on the REPORTER's gang colour row (game+0x214[gang]); in SP all
// member reports carry the player's own colour. The recode models the one
// human inbox, so producers only file human-gang reports — the colour
// indexing is kept faithfully (MP-shaped) via GangDef::colour_index.
#pragma once

#include <array>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

namespace goc::core {

// Retail message record byte +1 (0..11) — the type the reader's category
// mapping consumes (0-2 violence / 3-7 business / 8 police /
// 9-11 civic; verified per builder in the decompile corpus, 048 bucket).
enum class TelegramKind : std::uint8_t {
    UnderAttack = 0,     // 0x480360 "I'm under attack!"
    Dead = 1,            // 0x480530 "DEAD!"
    Fight = 2,           // 0x480700 "There's a fight going on!"
    Kidnapped = 3,       // 0x4808C0 "I've been kidnapped!"
    PoliceRaid = 4,      // 0x480A90 "The police are raiding my site!"
    FbiRaid = 5,         // 0x480C60 "The F.B.I. are raiding my site!"
    Arrested = 6,        // 0x480E30 "I've been arrested!"
    SeenRival = 7,       // 0x481000 "I've just seen %s moving round here!"
    OrderFailed = 8,     // 0x481290 "%s order failed."
    OrderWaiting = 9,    // 0x481480 "I'm waiting to do the %s order."
    OrderStarting = 10,  // 0x481670 "I'm about to start the %s order."
    OrderCompleted = 11, // 0x481860 "I've completed the %s order."
};

// One raw producer event (the retail thunk-call argument set). reporter 0 =
// a SITE reports (raids / seen-rival from a gang-run business cell).
struct TelegramRawEvent {
    TelegramKind kind = TelegramKind::UnderAttack;
    std::uint32_t reporter_index1 = 0;   // person entity index + 1 (0 = site)
    std::uint8_t order_kind = 0;         // order reports: the OrderKind byte
    std::int8_t seen_gang = -1;          // SeenRival: the spotted gang
    // SeenRival's spotted person (entity index + 1; 0 = none —
    // the composer then names the gang, the earlier reduction).
    std::uint32_t seen_index1 = 0;
    std::uint16_t cell_c = 0xFFFF;       // event anchor (reader GOTO)
    std::uint16_t cell_r = 0xFFFF;
};

// One composed telegram (the retail record: type byte + the body template
// `"%s: %s\n%s: %s\n%s: %s"` = From / Location / Message).
struct Telegram {
    std::uint8_t type = 0;               // TelegramKind as the record byte
    std::string from;                    // `rank "nick" surname` slot
    std::string location;                // 0x60C590 street-composer slot
    std::string message;                 // verbatim builder string
    int cell_c = -1, cell_r = -1;        // the reader's GOTO anchor
    std::uint32_t week = 0;
    // The 0x18-byte record fields the insert reads: +20 the global
    // build serial (dword_79B64C++ in every builder; a far replacement
    // INHERITS the replaced record's), +12 the reporter's Pos6 (fine cell +
    // i8 sub-pixel offsets) the 1000 px test measures. `id` is the recode's
    // unique handle (the retired() drain names records by it).
    std::uint32_t serial = 0;
    std::uint32_t id = 0;
    int pos_c = -1, pos_r = -1;
    int sub_x = 0, sub_y = 0;
};

// The reader category of a record type (0x481C20 / 0x481E20): 0-2 violence,
// 3-7 business, 8 police, 9-11 civic; -1 = unloadable (the record drops).
inline int telegram_category(std::uint8_t type) {
    if (type <= 2) return 0;
    if (type <= 7) return 1;
    if (type == 8) return 2;
    if (type <= 11) return 3;
    return -1;
}

// 0x60ACF0 (thunk 0x40923C): the pixel distance between two records'
// Pos6 — 96 px per cell plus the sub-pixel offsets, an int32 sum of
// squares, truncating sqrt.
inline std::int64_t telegram_distance(const Telegram& a, const Telegram& b) {
    const int dx = 96 * (b.pos_c - a.pos_c) - a.sub_x + b.sub_x;
    const int dy = 96 * (b.pos_r - a.pos_r) - a.sub_y + b.sub_y;
    const int adx = dx < 0 ? -dx : dx;
    const int ady = dy < 0 ? -dy : dy;
    return static_cast<std::int64_t>(
        std::sqrt(static_cast<double>(adx * adx + ady * ady)));
}

// Producer sink + composed reader feed + the six generation mutes + the
// reader's live category lists. All transient session state (like the
// reader's display filters): a load starts with an empty feed and cleared
// mutes — nothing serialized.
class TelegramFeed {
public:
    static constexpr std::size_t kRawCap = 256;       // producer burst bound
    static constexpr std::size_t kComposedCap = 128;  // undrained (headless) cap
    static constexpr std::size_t kCategoryCap = 10;   // 0x481E20 `cmp edx, 0Ah`

    void push_raw(const TelegramRawEvent& ev) {
        if (raw_.size() < kRawCap) raw_.push_back(ev);
    }
    std::vector<TelegramRawEvent>& raw() { return raw_; }

    std::vector<Telegram>& composed() { return composed_; }
    const std::vector<Telegram>& composed() const { return composed_; }

    // inbox+146..151: [0..3] = gang COLOUR rows (widgets 104-107), [4] =
    // police (108), [5] = FBI (109). true = build skipped.
    std::array<bool, 6>& gen_mute() { return gen_mute_; }
    const std::array<bool, 6>& gen_mute() const { return gen_mute_; }

    // The inbox insert 0x481C20 -> 0x481E20, against the reader's
    // LIVE per-category lists (not a same-week key): only types 0 (an
    // identical record text), 2 (any fight report) and 7 (any seen-rival —
    // the compared fourth text line is EMPTY in every 0x481000 record, whose
    // format ends in "\n") dedupe; a match closer than 1000 px drops the NEW
    // record, a farther one is deleted (its serial passes to the new record)
    // and the scan goes on; every insert first evicts the category's oldest
    // record once it holds 10. Types 1, 3-6 and 8-11 never dedupe. Returns
    // false when the record is dropped. Removed records' ids collect in
    // retired() for the reader to drop (retire before adding composed()).
    bool insert(Telegram& t) {
        const int cat = telegram_category(t.type);
        if (cat < 0) return false;
        t.serial = next_serial_++;
        t.id = ++next_id_;
        auto& list = live_[static_cast<std::size_t>(cat)];
        if (t.type == 0 || t.type == 2 || t.type == 7) {
            for (std::size_t i = 0; i < list.size();) {
                const Telegram& old = list[i];
                bool match = old.type == t.type;
                if (match && t.type == 0)
                    match = old.from == t.from && old.location == t.location &&
                            old.message == t.message;
                if (!match) {
                    ++i;
                    continue;
                }
                if (telegram_distance(old, t) < 1000) return false;
                t.serial = old.serial;
                retire(old.id);
                list.erase(list.begin() + static_cast<std::ptrdiff_t>(i));
            }
        }
        if (list.size() >= kCategoryCap) {
            retire(list.front().id);
            list.erase(list.begin());
        }
        list.push_back(t);
        return true;
    }
    // The reader deleted a record (the live list loses it, so a later
    // duplicate is no longer suppressed).
    void erase(std::uint32_t id) {
        for (auto& list : live_)
            for (std::size_t i = 0; i < list.size(); ++i)
                if (list[i].id == id) {
                    list.erase(list.begin() + static_cast<std::ptrdiff_t>(i));
                    return;
                }
    }
    const std::array<std::vector<Telegram>, 4>& live() const { return live_; }
    std::vector<std::uint32_t>& retired() { return retired_; }
    // A fresh scene starts with empty reader lists.
    void reset_live() {
        for (auto& list : live_) list.clear();
        retired_.clear();
    }

private:
    // Undrained (headless) runs stay bounded, like composed().
    void retire(std::uint32_t id) {
        if (retired_.size() >= kComposedCap) retired_.erase(retired_.begin());
        retired_.push_back(id);
    }

    std::vector<TelegramRawEvent> raw_;
    std::vector<Telegram> composed_;
    std::array<bool, 6> gen_mute_{};
    std::array<std::vector<Telegram>, 4> live_;
    std::vector<std::uint32_t> retired_;
    std::uint32_t next_serial_ = 0;
    std::uint32_t next_id_ = 0;
};

}  // namespace goc::core
