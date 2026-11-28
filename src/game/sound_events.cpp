#include "game/sound_events.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>

namespace goc::game {

// ============================================================== bark table
// Speech_BarkNameTable 0x6AC060 - the full switch(id-2) jump table, 1:1.
// Names are the exe's wsprintf inputs ("Samples\\%s\\%s.wav"); the shipped
// files match case-insensitively (the VFS shim handles e.g. "books.wav").
const char* bark_name(int id) {
    static const char* const kNames[kBarkLast - kBarkFirst + 1] = {
        "Enemyspotted1",     // 2
        "Enemyspotted2",     // 3
        "Targetdestroyed1",  // 4
        "TargetDestroyed2",  // 5
        "TargetNotFound1",   // 6
        "TargetNotFound2",   // 7
        "Uh-Huh!",           // 8
        "Ah-Ah!",            // 9
        "Freeze",            // 10
        "Raid1",             // 11
        "Raid2",             // 12
        "Offer",             // 13
        "Books",             // 14
        "BuyPremises",       // 15
        "HereForTheMoney1",  // 16
        "HereForTheMoney2",  // 17
        "HereForTheMoney3",  // 18
        "Donation",          // 19
        "GetLoaded",         // 20
        "Unload",            // 21
        "RunBusiness",       // 22
        "SetUpBusiness",     // 23
        "GuardBusiness",     // 24
        "Extort1",           // 25
        "Extort2",           // 26
        "Extort3",           // 27
        "Extort4",           // 28
        "WordWanted1",       // 29
        "WordWanted2",       // 30
        "WordWanted3",       // 31
        "PubBomb1",          // 32
        "PubBomb2",          // 33
        "PubBomb3",          // 34
        "PubBomb4",          // 35
        "PrivBomb1",         // 36
        "PrivBomb2",         // 37
        "PrivBomb3",         // 38
        "PubFail",           // 39
        "PrivFail",          // 40
        "Kill1",             // 41
        "Kill2",             // 42
        "Kill3",             // 43
        "Kill4",             // 44
        "NoPlease1",         // 45
        "NoPlease2",         // 46
        "NoPlease3",         // 47
        "GotMe",             // 48
        "OkNormal1",         // 49
        "OkNormal2",         // 50
        "OkNormal3",         // 51
        "OkWeak1",           // 52
        "OkWeak2",           // 53
        "OkWeak3",           // 54
        "OkWeak4",           // 55
        "NotPaying1",        // 56
        "NotPaying2",        // 57
        "NotPaying3",        // 58
        "NotPaying4",        // 59
        "What1",             // 60
        "What2",             // 61
        "OkKidnap",          // 62
        "ThankYou",          // 63
        "NoArrest",          // 64
        "NoBribe",           // 65
        "NoPayola",          // 66
        "NoRecruit1",        // 67
        "NoRecruit2",        // 68
        "NoKidnap",          // 69
        "HuhNoWay1",         // 70
        "HuhNoWay2",         // 71
        "HuhNoWay3",         // 72
        "HuhNoWay4",         // 73
        "Targetdead1",       // 74
        "Targetdead2",       // 75
    };
    if (id < kBarkFirst || id > kBarkLast) return nullptr;
    return kNames[id - kBarkFirst];
}

std::string bark_rel_path(int id, bool female) {
    const char* n = bark_name(id);
    if (n == nullptr) return {};
    return std::string("Samples/") + (female ? "Female/" : "Male/") + n + ".wav";
}

// PlayOrderRefusedSpeech 0x5BBEE0 - switch(reason + 12) in 0..0xB; -9/-4
// are unhandled in the exe (fall through silent).
const char* refusal_name(int reason) {
    switch (reason) {
        case -12: return "NotEnoughGuns";
        case -11: return "CrimesPending";
        case -10: return "OnlyThisMuch";
        case -8: return "NotEnoughLand";
        case -7: return "NotEnoughMoney";
        case -6: return "NotEnoughBombs";
        case -5: return "NotEnoughCars";
        case -3: return "NotEnoughCars";
        case -2: return "NotEnoughPeople";
        case -1: return "NotEnoughTime";
        default: return nullptr;
    }
}

std::string refusal_rel_path(int reason, bool female) {
    const char* n = refusal_name(reason);
    if (n == nullptr) return {};
    return std::string("Samples/") + (female ? "Female/" : "Male/") + n + ".wav";
}

std::string death_rel_path(bool female) {
    return female ? "Samples/WomanDie.wav" : "Samples/ManDie.wav";
}

// ConstructionSounds_Load 0x702270's raw set, in its load order (slots
// 0..4; the 2x DuplicateSoundBuffer copies fill retail slots 5..14).
std::string construction_raw_rel(int i) {
    static const char* const kRaws[kConstructionRawCount] = {
        "Bulldozer", "Saw", "Hammering", "Excavator", "Jackhammer"};
    if (i < 0 || i >= kConstructionRawCount) return {};
    return std::string("Sound/") + kRaws[i] + ".raw";
}

// OnAssaultResolved 0x682980: kill mask -> Man/WomanKillAssault, else
// Man/WomanAssault (shipped Woman* names, the death-voice quirk fix).
std::string assault_rel_path(bool female, bool killed) {
    if (killed)
        return female ? "Samples/WomanKillAssault.wav"
                      : "Samples/ManKillAssault.wav";
    return female ? "Samples/WomanAssault.wav" : "Samples/ManAssault.wav";
}

// A-01 gender resolution (see the header note). An AUTHORED identity bit on
// the entity wins (Entity::gender, the person+0x28 bit0 model); otherwise a
// deterministic stand-in derives: police + gang units male, civilians ~50/50
// on a stable hash of id ^ appearance group (sprite_row packs 4 carried-item
// variants per group, so >>2 = the group). The Knuth multiplicative mix
// avalanches the bit so correlated id/group streams (sequential spawner ids)
// still split evenly.
bool person_female(const core::Entity& e) {
    if (e.kind != core::EntityKind::Person) return false;
    if (e.gender == 1) return false;                        // authored male
    if (e.gender == 2) return true;                         // authored female
    if (e.raw_tag >= 17 && e.raw_tag <= 20) return false;   // police: male-only rip
    if (e.gang >= 0) return false;                          // stock gang walks
    const std::uint32_t h =
        (e.id ^ (static_cast<std::uint32_t>(e.sprite_row) >> 2)) * 2654435761u;
    return ((h >> 16) & 1u) != 0;
}

// ==================================================== order -> bark table
namespace {
// Order kind -> bark picks, from the 0x401F32 call sites (spec Part C).
// `issue` plays when the order is taken, `complete` at the destination,
// `fail` on the executor's refused/failed branch (wave-17: driven by the
// OrderSystem failure feedback — the [success-path] rows
// closed). Fail rows carry only picks the corpus pins to the kind's call
// site; kinds whose fail branch has no RE'd bark stay {0,0} (the
// Msg_OrderFailed telegram is their only surface). Still unobservable and
// FILED ( addendum): PrivBomb 36..38 / PrivFail 40 (the
// 0x4D2950 public-vs-private target split is not decompiled), the parley
// Offer/Books 13/14 exchange (0x4C0780). (The 0x75E0E0 13 / 66 exchange rides
// OrderSystem::take_employ_police_barks since V2.2.)
// (Enemyspotted 2/3 — the 0x6F66E0 rival contact —
// rides World::take_street_look_barks.)
const OrderBarks kOrderBarkTable[] = {
    // kind              issue      complete   fail
    {0x00 /*GoTo*/, {8, 2}, {0, 0}, {0, 0}},
    {0x01 /*GuardLocation*/, {8, 2}, {24, 1}, {0, 0}},   // GuardBusiness (0x4CBD00)
    {0x02 /*RunBusiness*/, {8, 2}, {22, 1}, {0, 0}},     // RunBusiness (0x4CC070)
    {0x03 /*Shoot*/, {41, 4}, {74, 2}, {0, 0}},          // Kill1..4 / Targetdead (racket goal 0x4D6E40)
    {0x05 /*AdjustProtection*/, {8, 2}, {0, 0}, {0, 0}},
    {0x06 /*BuyPremises*/, {8, 2}, {15, 1}, {0, 0}},     // BuyPremises (0x4CC470)
    // HereForTheMoney issue (0x4CD730 rand+16); the till exchange is voiced
    // off the ExchangeOutcome surface (rand+52 OkWeak paid / rand+56
    // NotPaying when a till came up short) — ONE line per sweep, after the
    // one-pass serve (@0x4CDD07; review the core pushes a single
    // exchange per sweep), so `complete` is empty; the default/fail arm
    // barks the same NotPaying refusal.
    {0x07 /*CollectProtection*/, {16, 3}, {0, 0}, {56, 4}},
    {0x08 /*DeliverMoney*/, {19, 1}, {63, 1}, {0, 0}},   // Donation / ThankYou (0x4CE040)
    {0x09 /*SetUpBusiness*/, {8, 2}, {23, 1}, {0, 0}},   // SetUpBusiness (0x4CCEF0)
    {0x0C /*Explore*/, {8, 2}, {0, 0}, {0, 0}},
    {0x0D /*WorkAtBusiness*/, {8, 2}, {0, 0}, {0, 0}},
    {0x0E /*Patrol*/, {8, 2}, {0, 0}, {0, 0}},
    {0x0F /*Recruit*/, {13, 1}, {49, 3}, {67, 2}},       // Offer / OkNormal / NoRecruit1-2 (0x4CF0A0)
    {0x10 /*ReturnToBase*/, {8, 2}, {0, 0}, {0, 0}},
    {0x11 /*BribePerson*/, {13, 1}, {49, 3}, {65, 1}},   // Offer / OkNormal / NoBribe (0x4D0060)
    {0x12 /*ExtortBusiness*/, {25, 4}, {52, 4}, {56, 4}},   // Extort1..4 / OkWeak / NotPaying (0x4D0B10)
    {0x13 /*IntimidatePerson*/, {29, 3}, {52, 4}, {70, 4}}, // WordWanted / OkWeak / HuhNoWay (0x4D1200's 52-or-70 pair)
    {0x14 /*Kidnap*/, {62, 1}, {70, 4}, {69, 1}},        // OkKidnap / HuhNoWay / NoKidnap (0x4D45B0's 62-or-69 pair)
    {0x15 /*Raid*/, {8, 2}, {11, 2}, {0, 0}},            // Raid1/Raid2 shouted at the raid (0x4D2250/0x584940)
    {0x16 /*Meeting*/, {8, 2}, {0, 0}, {0, 0}},
    {0x17 /*Ambush*/, {8, 2}, {0, 0}, {0, 0}},
    // NoPlease exchange (0x4DFCB0); the fail arm (target holds out) takes
    // the grab site's OTHER line — rand+70 HuhNoWay, the victim refusing
    // to come along (0x4DFCB0 queues both; the branch split between them
    // is the closest reading, noted in the addendum).
    {0x18 /*AssaultPerson*/, {8, 2}, {45, 3}, {70, 4}},
    {0x19 /*BombBusiness*/, {8, 2}, {32, 4}, {39, 1}},   // bit2-CLEAR (stand-off THROW) arm PubBomb1..4 / PubFail; the bit2-SET (walk-in PLANT) arm overrides to PrivBomb 36..38 / PrivFail 40 (0x4D2950 @0x4D2D28/@0x4D2DAC; arm names per)
    {0x1A /*KillPerson*/, {41, 4}, {74, 2}, {0, 0}},     // Kill1..4 / Targetdead (0x4D6E40)
    {0x1B /*SmashUpBusiness*/, {8, 2}, {45, 3}, {0, 0}}, // NoPlease (0x4D3290; no RE'd fail bark)
    {0x1C /*TorchBusiness*/, {8, 2}, {32, 4}, {39, 1}},  // PubBomb / PubFail (0x4D3AB0's 39)
    {0x1D /*TailPerson*/, {29, 3}, {0, 0}, {0, 0}},      // WordWanted (0x4D45B0)
    // SOUND-LABEL (.1, X5.1): no kind-0x1E executor barks at the
    // end. The gang man's tick 0x4CB0C0 and the police squad's 0x747290
    // never call 0x401F32; sound 12 (Raid2) is played only by the raid
    // ticks 0x7477D0 (the police squad's, phase 3) and 0x584940.
    {0x1E /*GuardPosition*/, {8, 2}, {0, 0}, {0, 0}},
    {0x1F /*ExportGoods*/, {20, 1}, {21, 1}, {0, 0}},    // GetLoaded / Unload (0x4CB340)
    {0x20 /*ArrestEscort*/, {10, 1}, {0, 0}, {0, 0}},    // Freeze (0x5867D0/0x7496F0)
};
}  // namespace

const OrderBarks* order_barks(std::uint8_t kind) {
    for (const OrderBarks& row : kOrderBarkTable)
        if (row.kind == kind) return &row;
    return nullptr;
}

// ================================================ entity-class sound rows
// SoundMgr_UpdateEntitySound 0x6A89D0 - entity class byte -> Sound.dat def
// index per decompiled sub-state. Random spreads are listed per member so
// the whole referenced index set is bounds-testable.
// census: classes 8 and 9 are the TRAM and the TRAIN,
// not people (type byte +10; the Rooftop mobile pass and 0x52B940 agree): the
// "person sub-state +372" is the train's TrainState. DRIVEN = 0x08 0, 0x09 17 /
// 6 / 18, 0x0C 5 / 3, 0x0D
// 14 / 2 / 69 / 21, 0x10 51..58, 0x11 and the 0x1C tommy rows,
// the 0x1C bat / knife / fist rows at the landed beating and 48 at the throw
// release (one per event: retail fires per 0x6AC6D0 anim frame). ev+9 is settled
// 0x6A7B50 makes one event node per slot of 0x6A83D0(owner) (class 8
// and 9: 2, 0xD: 3, the rest 1) and writes the slot index into +9, so the rows on
// ev+9 == 1 are each owner's second voice, which is driven: 0x08 1, 0x09 16, 0x0D 4.
// (live): those three are gated one-shots, not loops, and def 1
// is the tram's bell: retail's person classes have no locomotion voice.
// So are the siren 14 and the train's 17 and 18 (Sound.dat byte +14 = 0).
// 0x19 62 is the press walker's action 7 event frame (0x702B40 L80), driven by
// ReporterPatrol. Goal 13 (order_bout.cpp, behind its switch) drives 0x1C kick 67 / 68
// (move 14 of the picker 0x465330) and the coup 45 (a pistol holder's moves 12 / 15
// against a stamina-1 loser) at their 0x6AC6D0 event frames.
const EntitySoundRow kEntitySoundTable[] = {
    {0x08, 1, "tram: the bell, second voice, ev+9 == 1 [driven, one-shot]"},
    {0x08, 0, "tram: moving (owner+79) [driven]"},
    {0x09, 16, "train: second voice, ev+9 == 1 [driven, one-shot]"},
    {0x09, 17, "train: TrainState 1 accel [driven, one-shot]"},
    {0x09, 6, "train: TrainState 2 run / 3 brake [driven]"},
    {0x09, 18, "train: TrainState 4 crawl [driven, one-shot]"},
    {0x0C, 5, "van: moving (owner+79 == 1) [driven, one-shot asked for again]"},
    {0x0C, 3, "van: held (owner+79 4 / 6) [driven]"},
    {0x0D, 14, "vehicle B: siren (+88 in {3,9}, flags&2, +90<4) [one-shot, latch 0x10]"},
    {0x0D, 2, "vehicle B: drive"},
    {0x0D, 69, "vehicle B: precinct siren (class-18 unit +16 == 3)"},
    {0x0D, 4, "vehicle B: second voice, moving, ev+9 == 1 [driven, one-shot]"},
    {0x0D, 21, "vehicle B: horn (+88 == 6/7)"},
    {0x10, 51, "shooter: pistol spread rand%5 + 51 (51..56)"},
    {0x10, 56, "shooter: pistol spread top"},
    {0x10, 57, "shooter: tommy pair (owner+40 & 1)"},
    {0x10, 58, "shooter: tommy pair"},
    {0x11, 62, "police/FBI (0x11/0x13) use, animSet 1 rifle [AUD-1b driven]"},
    {0x11, 44, "police/FBI use, animSet 2 shotgun [AUD-1b driven]"},
    {0x11, 45, "police/FBI use, animSet 9 pistol [AUD-1b driven]"},
    {0x11, 41, "police/FBI use, animSet 10 twin pistols [AUD-1b driven]"},
    {0x19, 62, "class 0x19 use, animSet 6 camera [driven: ReporterPatrol's action 7]"},
    {0x1C, 42, "gang 28-31 use, animSet 3 tommy (rand&1 ? 42 : 60) [AUD-1b driven]"},
    {0x1C, 60, "gang 28-31 use, animSet 3 tommy [AUD-1b driven]"},
    {0x1C, 49, "gang 28-31 use, animSet 4/5 bat/club (49 + (rand&1==0)) [driven at the beating]"},
    {0x1C, 50, "gang 28-31 use, animSet 4/5 [driven at the beating]"},
    {0x1C, 48, "gang 28-31 throw 0xB; punch 0xF/0x10 unarmed [driven]"},
    {0x1C, 64, "gang 28-31 punch 0xF/0x10 unarmed [driven at the beating]"},
    {0x1C, 65, "gang 28-31 punch 0xF/0x10 knife [driven at the beating]"},
    {0x1C, 66, "gang 28-31 punch 0xF/0x10 knife [driven at the beating]"},
    {0x1C, 45, "gang 28-31 coup 0xE [driven: goal 13 event frame]"},
    {0x1C, 67, "gang 28-31 kick 0xC (67 + (rand&1==0)) [driven: goal 13 event frame]"},
    {0x1C, 68, "gang 28-31 kick 0xC [driven: goal 13 event frame]"},
    {0x1C, 43, "gang 28-31 tommy burst tail after 42 [AUD-1b driven]"},
    {0x1C, 61, "gang 28-31 tommy burst tail after 60 [AUD-1b driven]"},
};
const std::size_t kEntitySoundTableSize =
    sizeof(kEntitySoundTable) / sizeof(kEntitySoundTable[0]);

// ============================================================ Log.dat curve
// Data\Log.dat: 5000 x s16 centibels (10000 bytes exactly).
std::optional<LogCurve> parse_log_curve(const std::vector<std::uint8_t>& bytes) {
    if (bytes.size() != 10000) return std::nullopt;
    LogCurve c;
    c.v.resize(5000);
    std::memcpy(c.v.data(), bytes.data(), 10000);
    return c;
}

std::optional<LogCurve> load_log_curve(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return std::nullopt;
    std::vector<std::uint8_t> bytes{std::istreambuf_iterator<char>(f),
                                    std::istreambuf_iterator<char>()};
    return parse_log_curve(bytes);
}

LogCurve synth_log_curve() {
    // Empirical fit of the shipped file (verified entry-exact at the probed
    // anchors: [500] = -3600, [1000] = -2516, [4000] = -348, [0..8] = -10000):
    // trunc-toward-zero of 3600*log10(i/5000), floored at -10000.
    LogCurve c;
    c.v.resize(5000);
    c.v[0] = -10000;
    for (int i = 1; i < 5000; ++i) {
        const double v = 3600.0 * std::log10(static_cast<double>(i) / 5000.0);
        c.v[static_cast<std::size_t>(i)] =
            static_cast<std::int16_t>(std::max(-10000.0, std::trunc(v)));
    }
    return c;
}

// SoundEvent_UpdatePitchPan 0x6AABD0 step 1:
//   idx = min(20 * |rel|, 4999); pan = curve[4999 - idx], negated when rel<0.
int pan_centibels(const LogCurve& c, int rel_pan) {
    if (!c.valid()) return 0;
    const int a = rel_pan < 0 ? -rel_pan : rel_pan;
    int idx = 20 * a;
    if (idx > 4999) idx = 4999;
    const int pan = c.v[static_cast<std::size_t>(4999 - idx)];
    return rel_pan < 0 ? -pan : pan;
}

// SoundEvent_ComputePanVolume3D 0x6A99B0 volume ramp (exact integer math).
int attenuate_volume(int base_vol, int dist, int min_dist, int max_dist) {
    if (dist > max_dist) return -1;
    if (dist <= min_dist) return base_vol;
    if (max_dist <= min_dist) return base_vol;
    const int frac = ((dist - min_dist) << 8) / (max_dist - min_dist);
    return base_vol - ((base_vol * frac) >> 8);
}

void pan_gains(int pan_cb, float& left, float& right) {
    if (pan_cb >= 0) {   // pan right: the LEFT channel is attenuated
        left = centibels_to_gain(-pan_cb);
        right = 1.0f;
    } else {             // pan left: the RIGHT channel is attenuated
        left = 1.0f;
        right = centibels_to_gain(pan_cb);
    }
}

PanCurve PanCurve::synthetic() {
    PanCurve p;
    p.c_ = synth_log_curve();
    return p;
}

PanCurve PanCurve::from_file_or_synthetic(const std::string& path) {
    if (!path.empty()) {
        if (auto c = load_log_curve(path)) {
            PanCurve p;
            p.c_ = std::move(*c);
            return p;
        }
    }
    return synthetic();
}

std::int16_t PanCurve::at(int i) const {
    if (!c_.valid()) return 0;
    i = std::clamp(i, 0, 4999);
    return c_.v[static_cast<std::size_t>(i)];
}

float PanCurve::vol_gain(int vol) const {
    return centibels_to_gain(at(std::clamp(vol, 0, 4999)));
}

// ================================================================ service
namespace {
// Shoot-family order kinds whose in-range phase sustains gunfire. (0x0F
// left the set with the Recruit adjudication — 0x4CF0A0 fires no shots.)
bool is_shoot_order(std::uint8_t k) {
    return k == 0x03 /*Shoot*/ || k == 0x1A /*KillPerson*/ ||
           k == 0x17 /*Ambush*/;
}
// Executors whose kill tail barks Targetdead (rand%2 + 74): the shoot
// family plus the 0x4D0060 (bribe) / 0x4D1200 (intimidate) / 0x4D45B0
// (tail-kidnap) / 0x4D6060 (abduct) call sites — rows all carry
// the rand+74 line when the exchange ends with the target dead.
bool has_targetdead_tail(std::uint8_t k) {
    return is_shoot_order(k) || k == 0x11 /*BribePerson*/ ||
           k == 0x13 /*IntimidatePerson*/ || k == 0x14 /*Kidnap*/ ||
           k == 0x18 /*AssaultPerson*/;
}
bool snd_debug_enabled() {
    // getenv_s avoids MSVC's C4996 on getenv; only presence matters.
    static const bool on = [] {
#if defined(_MSC_VER)
        std::size_t len = 0;
        getenv_s(&len, nullptr, 0, "GOC_SND_DEBUG");
        return len != 0;
#else
        return std::getenv("GOC_SND_DEBUG") != nullptr;
#endif
    }();
    return on;
}
}  // namespace

void SoundEventService::entity_iso_pos(const core::Entity& e, int& x, int& y) {
    // The renderer's person anchor (iso_view draw_person) in iso px space:
    // matches the camera-focus convention the app pans in.
    const int fc = e.fine_col, fr = e.fine_row;
    const int a3 = 3 * (fc + fr);
    const int num = 3 * (fr - fc);
    const int a4 = (num >= 0) ? (num + 1) / 2 : num / 2;
    x = 32 * a3 + e.sub_x + e.sub_y;
    y = 32 * (a4 - 2) + ((e.sub_y - e.sub_x) >> 1) + 53 - 16 * (a3 & 1);
}

void SoundEventService::cell_iso_pos(int fine_col, int fine_row, int& x, int& y) {
    const int a3 = 3 * (fine_col + fine_row);
    const int num = 3 * (fine_row - fine_col);
    const int a4 = (num >= 0) ? (num + 1) / 2 : num / 2;
    x = 32 * a3 + 48;            // centre of the 96px ground diamond
    y = 32 * a4 + 16;
}

void SoundEventService::clip_def(int sample, int& base_vol, int& min_d,
                                 int& max_d, int& doppler) const {
    base_vol = 2000;
    min_d = kDefaultMinDist;
    max_d = kDefaultMaxDist;
    doppler = 0;
    if (is_construction_sample(sample)) {
        // The construction raws carry no Sound.dat def row; the profile is
        // the def 70..73 family's (2000/535/107 - the rows
        // associates with embedded construction copies): a short-range
        // city-ambience bed, audible only near the site.
        min_d = 107;
        max_d = 535;
        return;
    }
    if (dat_ != nullptr && sample >= 0 &&
        dat_->valid_clip(static_cast<std::size_t>(sample))) {
        const assets::SoundClip& c = dat_->clip(static_cast<std::size_t>(sample));
        base_vol = c.base_vol;
        min_d = c.min_dist;
        max_d = c.max_dist;
        doppler = c.doppler;
    }
}

// The request 0x6AB330 for a second voice, live in retail: all
// three defs start with loop = 0 and are never stopped early. A def with a period
// (+0x20) is refused unless the shared roll divides by it, so the tram's period of 120
// rings about once in 12 s. A voice already playing isn't restarted (ev+10 & 1), and
// 0x6A99B0 culls beyond the def's max distance. Byte +13 is the instance count less one.
void SoundEventService::request_second_voice(std::vector<AudioEvent>& out,
                                             std::uint32_t owner, int def, int x, int y,
                                             int dist, const SoundListener& lis) {
    if (dat_ == nullptr || !dat_->valid_clip(static_cast<std::size_t>(def))) return;
    const assets::SoundClip& c = dat_->clip(static_cast<std::size_t>(def));
    if (c.period != 0 && second_roll_ % static_cast<std::uint32_t>(c.period) != 0) return;
    if (dist > c.max_dist) return;
    std::size_t playing = 0;
    for (const SecondVoice& v : second_voices_) {
        if (v.owner == owner && v.def == def) return;
        if (v.def == def) ++playing;
    }
    if (playing > ((c.flags >> 8) & 0xFFu)) return;
    emit_clip(out, def, x, y, lis, false, "second voice");
    second_voices_.push_back(
        {owner, def, static_cast<double>(c.pcm.size()) / dat_->sample_rate()});
}

bool SoundEventService::clip_loops(int def) const {
    if (dat_ == nullptr || !dat_->valid_clip(static_cast<std::size_t>(def))) return true;
    return ((dat_->clip(static_cast<std::size_t>(def)).flags >> 16) & 0xFFu) != 0;
}

bool SoundEventService::first_voice_busy(std::uint32_t owner) const {
    // VAN-SOUND-ROWS: the van's def 5 is a first-voice one-shot too (loop byte 0).
    for (const SecondVoice& v : second_voices_)
        if (v.owner == owner && (v.def == kSampleSiren || v.def == 17 || v.def == 18 ||
                                 v.def == kSampleEngineStart))
            return true;
    return false;
}

void SoundEventService::queue_bark(int id, bool female, int x, int y,
                                   const char* what) {
    if (bark_name(id) == nullptr) return;
    // SoundMgr_QueueSpeechSamples 0x6ABEA0 gates: sound on, speed <= 1,
    // 3 slots, drop when full.
    if (!speech_ok_) return;
    if (speech_q_.size() >= static_cast<std::size_t>(kSpeechSlots)) return;
    speech_q_.push_back({id, female, x, y, what});
}

void SoundEventService::emit_clip(std::vector<AudioEvent>& out, int sample,
                                  int x, int y, const SoundListener& lis,
                                  bool combat, const char* what,
                                  int max_dist_override) {
    int base_vol, min_d, max_d, doppler;
    clip_def(sample, base_vol, min_d, max_d, doppler);
    if (max_dist_override > 0) max_d = max_dist_override;
    // Sound_PlayCombatOneShot 0x6ABCA0 plays its category one-shots at
    // `def volume - 1000` ('s minor-BUG row, wave-18). The
    // service's combat flag marks exactly those emits (death gunshot/
    // scream + the cadence shots); the 0x6ABB70/0x6ABBE0/0x6ABC40
    // helpers (gunshots 39/40, explosion 74, blast 46) are separate
    // functions with no offset and emit with combat == false here.
    if (combat && base_vol > 0) base_vol = std::max(0, base_vol - 1000);
    const double dx = static_cast<double>(x) - lis.x;
    const double dy = static_cast<double>(y) - lis.y;
    const int dist = static_cast<int>(std::sqrt(dx * dx + dy * dy));
    const int vol = attenuate_volume(base_vol, dist, min_d, max_d);
    if (vol < 0) {
        // 0x6A99B0: beyond the def's max distance -> never played. Logged
        // (RA2-02) so the faithful quiet-when-far model stays observable:
        // the sim DID fire the event; the listener was simply too far.
        if (snd_debug_enabled())
            std::printf("[snd] drop clip %d '%s' at (%d,%d) dist %d > max %d\n",
                        sample, what, x, y, dist, max_d);
        return;
    }
    const float gain = curve_.vol_gain(vol);
    // Screen-relative pan (0x6AABD0): rel = view half-width - screen x,
    // which reduces to (cam - emitter) * zoom.
    const int rel = static_cast<int>((lis.x - static_cast<double>(x)) * lis.zoom);
    float l, r;
    pan_gains(curve_.pan_cb(rel), l, r);
    AudioEvent ev;
    ev.type = AudioEvent::Type::Clip;
    ev.sample = sample;
    ev.left = gain * l;
    ev.right = gain * r;
    ev.combat = combat;
    ev.what = what;
    ev.ex = x;
    ev.ey = y;
    if (snd_debug_enabled())
        std::printf("[snd] clip %d '%s' at (%d,%d) dist %d gain %.2f/%.2f\n",
                    sample, what, x, y, dist, ev.left, ev.right);
    out.push_back(std::move(ev));
}

// One 068xxxx-family voice (ManDie/WomanDie + the wave-18 assault lines):
// the original streams these flat wherever they happen; the recode
// attenuates/pans on the scream def's distances so off-screen violence
// stays quiet (the documented deviation - keep attenuated).
void SoundEventService::emit_voice(std::vector<AudioEvent>& out,
                                   const std::string& rel, bool female,
                                   int x, int y, const SoundListener& lis,
                                   const char* what) {
    int base_vol, min_d, max_d, dop;
    clip_def(female ? kDefScreamFemale : kDefScreamMale, base_vol, min_d,
             max_d, dop);
    const double ddx = static_cast<double>(x) - lis.x;
    const double ddy = static_cast<double>(y) - lis.y;
    const int dist = static_cast<int>(std::sqrt(ddx * ddx + ddy * ddy));
    const int vol = attenuate_volume(base_vol, dist, min_d, max_d);
    if (vol < 0) {
        if (snd_debug_enabled())
            std::printf("[snd] drop voice %s at (%d,%d) dist %d > max %d\n",
                        rel.c_str(), x, y, dist, max_d);
        return;
    }
    float l, r;
    pan_gains(curve_.pan_cb(
                  static_cast<int>((lis.x - static_cast<double>(x)) * lis.zoom)),
              l, r);
    AudioEvent ev;
    ev.type = AudioEvent::Type::Voice;
    ev.rel_path = rel;
    ev.female = female;
    ev.left = curve_.vol_gain(vol) * l;
    ev.right = curve_.vol_gain(vol) * r;
    ev.combat = true;
    ev.what = what;
    ev.ex = x;
    ev.ey = y;
    if (snd_debug_enabled())
        std::printf("[snd] voice %s (%s) dist %d\n", ev.rel_path.c_str(), what,
                    dist);
    out.push_back(std::move(ev));
}

// The per-weapon sample 0x6A89D0 plays over the base
// gunshot for one released shot (action 7 'use'). Police 17 / FBI 19: rifle
// 62, shotgun 44, pistol 45, twin pistols 41. Gang 28..31: the same plus the
// tommy gun's rand&1 ? 42 : 60 (the loop pair, tail 43 / 61). Other classes
// (and the melee / camera rows, which no recode shot produces) -> -1.
// The 0x6ABCA0 category switch (a4): 1 = (rand&1)==0 ? 64 : 48;
// 2 = ((rand&1)==0) + 67; 3 = re-dispatch as ((rand&1)==0) + 1 (one more
// draw for the pick); 4 = rand&7 (> 5 -> 0) + 51; 5 = ((rand&1)==0) + 57;
// 6 = 45; anything else plays nothing (-1).
int melee_row_def(int anim_set, core::IRng& rng) {
    switch (anim_set) {
        case 4:
        case 5: return 49 + ((rng.next_u32() & 1u) == 0 ? 1 : 0);
        case 11: return 65 + ((rng.next_u32() & 1u) == 0 ? 1 : 0);
        case 0: return (rng.next_u32() & 1u) != 0 ? 48 : 64;
        default: return -1;
    }
}

int train_state_sample(int state) {
    switch (state) {
        case 1: return 17;
        case 2:
        case 3: return 6;
        case 4: return 18;
        default: return -1;
    }
}

int combat_one_shot_def(int category, core::IRng& rng) {
    if (category == 3) category = ((rng.next_u32() & 1u) == 0) ? 2 : 1;
    switch (category) {
        case 1: return (rng.next_u32() & 1u) == 0 ? kDefScreamFemale : kDefScreamMale;
        case 2: return kDefBodyFallA + ((rng.next_u32() & 1u) == 0 ? 1 : 0);
        case 4: {
            std::uint32_t v = rng.next_u32() & 7u;
            if (v > 5u) v = 0;
            return kDefGunshotBase + static_cast<int>(v);
        }
        case 5: return kDefTommyBase + ((rng.next_u32() & 1u) == 0 ? 1 : 0);
        case 6: return kDefRicochet;
        default: return -1;
    }
}

int weapon_layer_def(int raw_tag, int weapon, std::uint32_t r) {
    const bool police = raw_tag == 0x11 || raw_tag == 0x13;
    const bool gang = raw_tag >= 0x1C && raw_tag <= 0x1F;
    if (!police && !gang) return -1;
    switch (weapon) {
        case 1: return 62;
        case 2: return 44;
        case 9: return 45;
        case 10: return 41;
        case 3:
            if (!gang) return -1;
            return (r & 1u) ? kDefTommyLoopA : kDefTommyLoopB;
        default: return -1;
    }
}

int tommy_tail_def(int loop_def) {
    return loop_def == kDefTommyLoopA ? kDefTommyTailA : kDefTommyTailB;
}

std::vector<AudioEvent> SoundEventService::update(core::World& world,
                                                  const SoundListener& lis,
                                                  double dt) {
    std::vector<AudioEvent> out;
    const std::vector<core::Entity>& ents = world.entities().all();
    // Speech gate (0x6ABEA0/0x6AC400): the game-speed check game+0x16D8 <= 1
    // covers both queueing and streaming; fast-forward suppresses speech
    // wholesale (a paused sim produces no new events, so pause needs no gate).
    speech_ok_ = lis.speed_mult <= 1;
    // Human leader identity (R6 DEFAULT_GENDER override target).
    human_boss_index1_ = 0;
    int human_gang = -1;
    for (std::size_t g = 0; g < world.gangs().size(); ++g)
        if (world.gangs()[g].human) {
            human_boss_index1_ = world.designated_boss_index1(g);
            human_gang = static_cast<int>(g);
            break;
        }

    if (snaps_.size() < ents.size()) snaps_.resize(ents.size());
    const core::CityGrid* grid = world.grid();
    const std::size_t n_cells = grid != nullptr ? grid->cell_count() : 0;
    // AMBIENT-DRIVERS: a car with its engine running, by its own state.
    // VAN-SOUND-ROWS: the recode's stand-in for the mover's state byte +79 != 0
    // (0x6121F0: 0 is the parked / pick-next state, 1 moving, 4 / 6 held): a journey's car with
    // its driver, or ambient traffic (DrivingSystem::ambient_traffic: the tag-13 car and the
    // tag-12 van, 0x53B0A0 makes both with no person).
    const auto car_running = [grid](const core::Entity& v) {
        return v.driver_index1 != 0 ||
               (grid != nullptr && core::DrivingSystem::ambient_traffic(v, *grid));
    };
    // Prime pass: first frame (or a scene swap, detected by the cell-count
    // change) adopts the world state without back-barking history.
    const bool prime = !primed_ || prev_racket_.size() != n_cells;
    if (prime) card_kills1_.clear();   // scene swaps drop pending C1 marks

    // ---- wave-17 order-bark lane: refusal voices + fail-branch barks ------
    // The executors' refusal feedback and the collect
    // sweep's per-till exchanges (§5's 0x4CD730 row), drained from the
    // OrderSystem's accumulating audio surfaces. Entities with a feedback
    // row this frame suppress their success completion bark below (the
    // retail exchange picks ONE branch line, never both). The drain always
    // runs (the surfaces must not build up); prime frames discard.
    std::vector<std::uint32_t> failed_frame;
    {
        const std::vector<core::OrderFeedback> fb =
            world.orders().take_audio_feedback();
        const auto exch = world.orders().take_exchanges();
        // Business-owner voice for counterpart lines at a cell: the same
        // deterministic identity hash the racket-flip sweep uses.
        const auto owner_fem = [](std::uint16_t fc, std::uint16_t fr) {
            return (((static_cast<std::uint32_t>(fc) * 31u) ^ fr) & 1u) != 0;
        };
        for (const core::OrderFeedback& f : fb) {
            if (prime || f.entity_index >= ents.size()) continue;
            failed_frame.push_back(f.entity_index);
            const core::Entity& e = ents[f.entity_index];
            if (!e.alive) continue;   // a dead executor voices nothing
            if (f.reason < 0) {
                // Reasoned refusal -> PlayOrderRefusedSpeech 0x5BBEE0:
                // reason -12..-1 -> NotEnough*/CrimesPending/OnlyThisMuch,
                // streamed FLAT through the object voice handle (no speech
                // queue, no camera gate, no speed gate — the exe's only
                // gate is the +0x33EC idle handle, modelled by the app's
                // refusal hold). HUMAN gang only: the retail voice answers
                // the player through the game object's single handle; an
                // AI gang's internal funds gate never spoke. Voice: the
                // executor's identity bit (the gender arg's retail source
                // is un-RE'd; every other speech path genders by the
                // speaking entity — the adjudicated reading
                // addendum).
                if (human_gang < 0 || e.gang != human_gang) continue;
                if (refusal_name(f.reason) == nullptr) continue;
                AudioEvent ev;
                ev.type = AudioEvent::Type::Refusal;
                ev.reason = f.reason;
                ev.female = female_of(e, f.entity_index);
                ev.what = refusal_name(f.reason);
                if (snd_debug_enabled())
                    std::printf("[snd] refusal %d '%s' [%s] (%s)\n", f.reason,
                                ev.what, ev.female ? "F" : "M",
                                core::order_name(f.kind));
                out.push_back(std::move(ev));
                continue;
            }
            // Plain fail -> the kind's refused-branch bark, when pinned.
            const OrderBarks* ob =
                order_barks(static_cast<std::uint8_t>(f.kind));
            if (ob == nullptr || !ob->fail.valid()) continue;
            int bx = 0, by = 0;
            bool fem;
            if (f.fc != 0xFFFF) {
                // Business exchange: the counterpart OWNER speaks at the
                // counter (the racket-flip sweep's convention).
                cell_iso_pos(f.fc, f.fr, bx, by);
                fem = owner_fem(f.fc, f.fr);
            } else {
                entity_iso_pos(e, bx, by);
                // Person exchange: the refusing TARGET's line (0x401F32
                // passes the exchange partner); targetless fails fall
                // back to the executor's own voice (PubFail's report).
                const Snap& s = snaps_[f.entity_index];
                if (s.valid && s.order_target1 > 0 &&
                    s.order_target1 <= ents.size())
                    fem = female_of(ents[s.order_target1 - 1],
                                    s.order_target1 - 1);
                else
                    fem = female_of(e, f.entity_index);
            }
            int fail_id = ob->fail.pick(rnd());
            // (row 40 closed): the bomb FAIL splits on
            // bit2 like the success — the bit2-SET (walk-in PLANT) fail voices
            // PrivFail 40 (0x4D2950 @0x4D2DAC); the bit2-CLEAR (stand-off THROW) fail keeps
            // PubFail 39 (@0x4D31C0).
            if (f.kind == core::OrderKind::BombBusiness &&
                f.entity_index < snaps_.size() &&
                snaps_[f.entity_index].valid &&
                snaps_[f.entity_index].order_area_small)
                fail_id = 40;
            queue_bark(fail_id, fem, bx, by, "order fail");
        }
        for (const auto& x : exch) {
            if (prime || x.entity_index >= ents.size()) continue;
            // Per-till serve exchange (0x4CD730): OkWeak 52..55 when the
            // till pays, NotPaying 56..59 when it refuses — the owner's
            // line at the counter cell.
            int cx = 0, cy = 0;
            cell_iso_pos(x.fc, x.fr, cx, cy);
            queue_bark((x.refused ? 56 : 52) + static_cast<int>(rnd() % 4u),
                       owner_fem(x.fc, x.fr), cx, cy,
                       x.refused ? "till refused" : "till paid");
        }
    }

    // ---- wave-18 detonation observer (rows) ----
    // Cell_OnViolenceEvent 0x524820 plays the blast at parameter-pick time:
    // bomb (fireKind 1) and molotov (2) -> def 46 through Sound_PlaySample46At
    // 0x6ABC40(96x, 96y, 10000) with the extra arg read as the RADIUS
    // override (heard across town, the 39/40/74 long-range family); torch/
    // incendiary (fireKind 3) -> def 74 through Sound_PlaySample74At
    // 0x6ABBE0 (the def's own 4999/10700/5350 fields). The recode
    // drains FireSystem's detonation feed — one row per APPLIED violence
    // event, so the sound follows the event exactly (an unarmed projectile
    // or one landing off a building strikes nothing and stays silent). The
    // old diff of the projectile list matched a projectile by its CELL,
    // which a flying projectile leaves every few ticks (each change would
    // have read as a blast). The blast anchors at the struck cell like every
    // other cell emitter (iso-anchor equivalence). The drain
    // always runs; prime frames discard (scene swaps must not blast stale
    // positions - the same convention as every other observer).
    for (const core::Detonation& d : world.fire().take_detonations()) {
        if (prime) continue;
        int cx = 0, cy = 0;
        cell_iso_pos(d.col, d.row, cx, cy);
        if (d.fire_kind == 3) {
            emit_clip(out, kDefExplosion, cx, cy, lis, false, "torch fire");
        } else {
            // fireKind 1 bomb / 2 molotov: def 46 at radius 10000
            // (0x6ABC40's a4).
            emit_clip(out, kDefSample46, cx, cy, lis, false,
                      d.fire_kind == 1 ? "bomb blast" : "molotov blast",
                      kBlastRadiusPx);
        }
    }

    // ---- one gunfire one-shot per released shot -------------------
    // SoundMgr_UpdateEntitySound 0x6A89D0 fires the shooter's gunshot once
    // per firing cycle (person classes 0x10..0x22: not latched, anim frame
    // +0x0F < 5 -> play, then set the ev+0x0A bit-0x10 latch); the recode's
    // firing cycle is the resolver's per-weapon release cadence, so every
    // ShotRelease the OrderSystem queued since the last frame plays exactly
    // one one-shot where the shooter stood (several per frame at fast
    // speed — one per shot, nothing from a timer). The def is that row's
    // pick: the shooter's +0x28 bit 0 (the person gender bit, —
    // the "tommy" label on 57/58 was a misreading) ? (rand&1)+57 :
    // rand%5+51. The drain always runs; prime frames discard.
    for (const core::ShotRelease& r : world.orders().take_released_shots()) {
        if (prime || r.shooter_index >= ents.size()) continue;
        const bool fem = female_of(ents[r.shooter_index], r.shooter_index);
        const int def = fem ? kDefTommyBase + static_cast<int>(rnd() & 1u)
                            : kDefGunshotBase + static_cast<int>(rnd() % 5u);
        core::Entity at;   // the release position through the person anchor
        at.fine_col = r.col;
        at.fine_row = r.row;
        at.sub_x = r.sub_x;
        at.sub_y = r.sub_y;
        int sx = 0, sy = 0;
        entity_iso_pos(at, sx, sy);
        emit_clip(out, def, sx, sy, lis, true, "combat shot");
        // (0x6A89D0 L315-659): the weapon sample layered
        // over the base pick - one per queued shot event, by class + weapon.
        const int layer = weapon_layer_def(ents[r.shooter_index].raw_tag,
                                           r.weapon, rnd());
        if (layer >= 0) {
            emit_clip(out, layer, sx, sy, lis, true, "weapon shot");
            if (layer == kDefTommyLoopA || layer == kDefTommyLoopB) {
                bool found = false;
                for (TommyLatch& t : tommy_)
                    if (t.shooter == r.shooter_index) {
                        t.def = layer;
                        t.idle_s = 0.0;
                        found = true;
                    }
                if (!found) tommy_.push_back({r.shooter_index, layer, 0.0});
            }
        }
    }
    // ---- Sound_PlayCombatOneShot 0x6ABCA0 cues ----------------
    // The core feeds one cue per retail call (OrderSystem::CombatSoundCue):
    // cat 3 at the assault grab (0x4DFCB0), cat 6 ricochet at the in-place
    // strike (0x4E0220, after its local-gang NoPlease bark rand%3+45), and
    // the fight emitters' cat 3 / 4 / 5 (0x6725A0). World point = the cue
    // cell + sub through the person anchor. Prime frames discard.
    for (const core::OrderSystem::CombatSoundCue& c :
         world.orders().take_combat_cues()) {
        if (prime) continue;
        core::Entity at;
        at.fine_col = c.col;
        at.fine_row = c.row;
        at.sub_x = c.sub_x;
        at.sub_y = c.sub_y;
        int cx = 0, cy = 0;
        entity_iso_pos(at, cx, cy);
        if (c.bark && human_gang >= 0 && c.gang == human_gang &&
            c.actor_index1 > 0 && c.actor_index1 <= ents.size()) {
            const std::size_t ai = c.actor_index1 - 1;
            queue_bark(kBarkNoPleaseBase + static_cast<int>(rnd() % 3u),
                       female_of(ents[ai], ai), cx, cy, "strike NoPlease");
        }
        const int def =
            c.category == core::OrderSystem::CombatSoundCue::kAnimStrike
                ? melee_row_def(c.anim_set, rng_)
                : c.category == core::OrderSystem::CombatSoundCue::kAnimKick
                ? combat_one_shot_def(2, rng_)   // 67 + ((rand&1)==0)
                : c.category == core::OrderSystem::CombatSoundCue::kAnimCoup
                ? combat_one_shot_def(6, rng_)   // 45
                : c.category == core::OrderSystem::CombatSoundCue::kAnimThrow
                      ? 48
                      : c.category == core::OrderSystem::CombatSoundCue::kAnimCamera
                            ? 62
                            : combat_one_shot_def(c.category, rng_);
        if (def >= 0) emit_clip(out, def, cx, cy, lis, true, "combat one-shot");
    }
    // The tommy burst tail - retail stops the loop and plays 43
    // (after 42) or 61 (after 60) once the shooter's action leaves 7..9
    // (latch +0x0A bit 0x20). The recode does not drive the use action, so
    // the recorded reduction ends the burst after kTommyTailGapS without a
    // release from that shooter (or at his death / removal).
    for (std::size_t k = 0; k < tommy_.size();) {
        TommyLatch& t = tommy_[k];
        t.idle_s += dt;
        const bool gone = t.shooter >= ents.size() || !ents[t.shooter].alive;
        if (prime || gone || t.idle_s > kTommyTailGapS) {
            if (!prime && t.shooter < ents.size()) {
                int tx = 0, ty = 0;
                entity_iso_pos(ents[t.shooter], tx, ty);
                emit_clip(out, tommy_tail_def(t.def), tx, ty, lis, true,
                          "tommy tail");
            }
            tommy_.erase(tommy_.begin() + static_cast<std::ptrdiff_t>(k));
        } else {
            ++k;
        }
    }

    // ---- Enemyspotted 2/3 (0x6F66E0 → 0x401F32 at the looker) ----
    // The core picks the id (rand % 2 + 2); the voice gender is the
    // looker's +0x28 bit 0 (female_of's stand-in where unauthored).
    for (const core::World::StreetLookBark& b : world.take_street_look_barks()) {
        if (prime || b.entity_index >= ents.size()) continue;
        int sx = 0, sy = 0;
        entity_iso_pos(ents[b.entity_index], sx, sy);
        queue_bark(b.bark, female_of(ents[b.entity_index], b.entity_index),
                   sx, sy, "enemy spotted");
    }
    // ---- RAID-TICK: sound 12 (Raid2) as the police squad's raid starts ----
    // 0x7477D0 phase 1 -> 3 plays it at the squad (0x401F32 -> 0x6ABEA0);
    // the core names the squad's leader. No gang gate.
    for (const core::World::StreetLookBark& b : world.take_raid_barks()) {
        if (prime || b.entity_index >= ents.size()) continue;
        int sx = 0, sy = 0;
        entity_iso_pos(ents[b.entity_index], sx, sy);
        queue_bark(b.bark, female_of(ents[b.entity_index], b.entity_index),
                   sx, sy, "police raid");
    }
    // ---- EMPLOY-POLICE-SQUAD (.2): the lawyer's Employ Police barks ----
    // 0x75E0E0 / 0x75FFF0 call 0x401F32 at the lawyer with his +0x28 bit 0 (the core pushes
    // only the local gang's): the consent 13; the refusal 13 with 66 in 0x6ABEA0's second
    // slot (a7 = 0, the male voice); the enlist 49 + rand() % 3 (the CRT rand, rolled here).
    for (const core::OrderSystem::EmployPoliceBark& b : world.orders().take_employ_police_barks()) {
        if (prime || b.entity_index >= ents.size()) continue;
        int sx = 0, sy = 0;
        entity_iso_pos(ents[b.entity_index], sx, sy);
        const bool fem = female_of(ents[b.entity_index], b.entity_index);
        const int first = b.first == 49 ? 49 + static_cast<int>(rnd() % 3u) : b.first;
        queue_bark(first, fem, sx, sy, "employ police");
        if (b.second != 0) queue_bark(b.second, false, sx, sy, "employ police refused");
    }

    // ---- wave-18 assault-victim pre-pass (OnAssaultResolved 0x682980) ----
    // The retail kill branch keys on ANY death during the assault mission
    // (desc[0x24] & 0x38000000): collect everyone currently targeted by an
    // AssaultPerson order - from live orders AND from last frame's snaps
    // (the landed beating completes+pops the order — never lethal itself
    // 0x4D6060 / the 0x465C20 blow only drain stamina — so a
    // death by any other hand on that same tick is visible only through
    // last frame's snap, which still names the victim). A death flip on a
    // collected victim voices Man/WomanKillAssault INSTEAD of the generic
    // death line (the assault mission owns that death's voice: the 068xxxx
    // handlers are per-mission-class virtuals).
    std::vector<std::uint32_t> assault_victims1;
    for (std::size_t k = 0; k < ents.size(); ++k) {
        const core::OrderQueue* q = world.orders().queue(k);
        const core::Order* cur = q != nullptr ? q->current() : nullptr;
        if (cur != nullptr && cur->kind == core::OrderKind::AssaultPerson &&
            cur->target_index1 != 0)
            assault_victims1.push_back(cur->target_index1);
        if (k < snaps_.size()) {
            const Snap& ks = snaps_[k];
            if (ks.valid && ks.has_order && ks.order_kind == 0x18 &&
                ks.order_target1 != 0)
                assault_victims1.push_back(ks.order_target1);
        }
    }

    // ---- per-entity observation ----------------------------------------
    for (std::size_t i = 0; i < ents.size(); ++i) {
        const core::Entity& e = ents[i];
        Snap& s = snaps_[i];
        int ex = 0, ey = 0;
        entity_iso_pos(e, ex, ey);

        const bool moved = s.valid && (s.col != e.fine_col || s.row != e.fine_row ||
                                       s.sx != e.sub_x || s.sy != e.sub_y);
        s.moved_t = moved ? 0.0 : s.moved_t + dt;

        // ---- A-02 vehicle one-shots (0x6A89D0 class 0xD rows) -------------
        // Horn (def 21, the +88 6/7 driver states): a driven car blocked mid-traffic -
        // stopped >1.5 s with another vehicle within one cell - honks on a cadence.
        // AMBIENT-DRIVERS (GOCS v96): "driven" is the car's own state, as retail's
        // rows read it (+79 / +88 of the vehicle, no person): a journey's car with its
        // driver, or an ambient traffic car (it runs on its own; it had the synthetic
        // driver before).
        // VAN-SOUND-ROWS: the horn is the class-0xD car's third voice (ev+9 == 2;
        // 0x6A83D0 gives class 0xD three slots, class 0xC one), so the tag-12 van has none.
        // The engine-start one-shot that stood here (def 5 on a car pulling away) was the
        // van's row (class 0xC, +79 == 1 -> def 5); retail's class-0xD rows never ask for
        // def 5 or def 3. The van's def 5 is its first voice now (the loop pass below).
        if (!prime && !lis.paused && e.kind == core::EntityKind::Vehicle &&
            e.raw_tag != 12 && e.on_map() && car_running(e)) {
            if (!moved && s.moved_t > 1.5 && s.moved_t < 120.0) {
                s.horn_cd -= dt * std::max(1, lis.speed_mult);
                if (s.horn_cd <= 0.0) {
                    s.horn_cd = 4.0 + 0.5 * static_cast<double>(rnd() % 12u);
                    bool blocked = false;
                    for (std::size_t k = 0; k < ents.size() && !blocked; ++k) {
                        if (k == i) continue;
                        const core::Entity& o = ents[k];
                        if (o.kind != core::EntityKind::Vehicle || !o.on_map())
                            continue;
                        if (std::abs(static_cast<int>(o.fine_col) -
                                     static_cast<int>(e.fine_col)) <= 1 &&
                            std::abs(static_cast<int>(o.fine_row) -
                                     static_cast<int>(e.fine_row)) <= 1)
                            blocked = true;
                    }
                    if (blocked)
                        emit_clip(out, kSampleHorn, ex, ey, lis, false, "horn");
                }
            } else {
                // Re-arm so a fresh stop waits ~4 s before the first honk.
                s.horn_cd = 2.5;
            }
        }

        if (s.valid && !prime && e.kind == core::EntityKind::Person) {
            // Death: gunshot + scream one-shots (Sound_PlayCombatOneShot
            // cats 4/1) + the gendered death voice (OnPersonDied 0x680810).
            // Gender = the A-01 identity-bit stand-in (person_female).
            if (s.alive && !e.alive) {
                const bool fem = female_of(e, i);
                // RE-findings C1: retail's card-kill EXECUTION (0x680730
                // local branch) plays NO combat one-shot — the only audio
                // is the gendered death voice. A victim marked by the kill
                // confirm skips the gunshot+scream approximation below;
                // the voice still plays. Marks are consumed on the flip.
                const auto ck =
                    std::find(card_kills1_.begin(), card_kills1_.end(),
                              static_cast<std::uint32_t>(i) + 1);
                const bool card_kill = ck != card_kills1_.end();
                if (card_kill) card_kills1_.erase(ck);
                if (!card_kill) {
                    emit_clip(out,
                              kDefGunshotBase +
                                  static_cast<int>(
                                      rnd() % static_cast<std::uint32_t>(
                                                  kDefGunshotCount)),
                              ex, ey, lis, true, "death gunshot");
                    emit_clip(out, fem ? kDefScreamFemale : kDefScreamMale,
                              ex, ey, lis, true, "death scream");
                }
                // The victim's voice line: a death under a live-or-just-
                // popped AssaultPerson order takes the assault mission's
                // OWN resolution line - Man/WomanKillAssault (0x682980's
                // kill mask, wave-18) - instead of the generic Man/WomanDie
                // (OnPersonDied 0x680810 family).
                const bool assault_kill =
                    std::find(assault_victims1.begin(), assault_victims1.end(),
                              static_cast<std::uint32_t>(i) + 1) !=
                    assault_victims1.end();
                emit_voice(out,
                           assault_kill ? assault_rel_path(fem, true)
                                        : death_rel_path(fem),
                           fem, ex, ey, lis,
                           assault_kill ? "kill-assault voice" : "death voice");
                // A killer whose current order targets this victim reports
                // it (the executors' tail: rand%2 + 74 Targetdead) — the
                // shoot family plus the bribe/intimidate/kidnap/abduct
                // sites whose rows carry the same rand+74 line.
                for (std::size_t k = 0; k < ents.size(); ++k) {
                    const core::OrderQueue* q = world.orders().queue(k);
                    const core::Order* cur = q != nullptr ? q->current() : nullptr;
                    if (cur == nullptr ||
                        !has_targetdead_tail(
                            static_cast<std::uint8_t>(cur->kind)))
                        continue;
                    if (cur->target_index1 != static_cast<std::uint32_t>(i) + 1)
                        continue;
                    int kx = 0, ky = 0;
                    entity_iso_pos(ents[k], kx, ky);
                    queue_bark(74 + static_cast<int>(rnd() % 2u),
                               female_of(ents[k], k), kx, ky, "target dead");
                    break;
                }
            }
            // Arrest flip: the escorting officer shouts Freeze (10, the
            // 0x5867D0/0x7496F0 sites; police are male-only in the rip); the
            // suspect answers NoArrest/GotMe (64/48, 0x49A530) in their own
            // voice.
            if (!s.arrested && e.arrested) {
                if (e.escort_officer > 0 && e.escort_officer <= ents.size()) {
                    int ox = 0, oy = 0;
                    entity_iso_pos(ents[e.escort_officer - 1], ox, oy);
                    queue_bark(10, false, ox, oy, "freeze");
                }
                queue_bark((rnd() & 1u) != 0 ? 64 : 48, female_of(e, i), ex, ey,
                           "arrest react");
            }
        }

        // Order transitions -> the bark call table (gang persons only; the
        // civilian director's GoTo legs stay silent via the gang gate).
        const core::OrderQueue* q = world.orders().queue(i);
        const core::Order* cur = q != nullptr ? q->current() : nullptr;
        if (e.kind == core::EntityKind::Person && e.gang >= 0 && e.on_map()) {
            const int now_kind =
                cur != nullptr
                    ? static_cast<int>(static_cast<std::uint8_t>(cur->kind))
                    : -1;
            const int was_kind = s.has_order ? s.order_kind : -1;
            if (s.valid && now_kind != was_kind) {
                if (!prime) {
                    // Completion: the exchange line where the unit stands.
                    // Kill/Shoot completions are voiced by the victim-death
                    // handler (Targetdead); Extort by the racket-flip sweep.
                    // An order that pushed failure feedback this
                    // frame takes its FAIL branch bark instead (drained
                    // above) — the success line is suppressed, matching
                    // retail's one-branch exchange pick.
                    // The reply is the COUNTERPART's line (0x401F32 passes
                    // the exchange partner), so a person target's gender
                    // routes it; targetless exchanges fall back to the unit.
                    const bool failed_now =
                        std::find(failed_frame.begin(), failed_frame.end(),
                                  static_cast<std::uint32_t>(i)) !=
                        failed_frame.end();
                    if (was_kind >= 0 && e.alive && !failed_now &&
                        !is_shoot_order(static_cast<std::uint8_t>(was_kind)) &&
                        was_kind != 0x12) {
                        const OrderBarks* ob =
                            order_barks(static_cast<std::uint8_t>(was_kind));
                        if (ob != nullptr && ob->complete.valid()) {
                            bool fem = female_of(e, i);
                            if (s.order_target1 > 0 &&
                                s.order_target1 <= ents.size())
                                fem = female_of(ents[s.order_target1 - 1],
                                                s.order_target1 - 1);
                            int bark_id = ob->complete.pick(rnd());
                            // (rows 36..38 closed):
                            // the bomb SUCCESS bark splits on the order's
                            // bit2 — the bit2-SET (walk-in PLANT) arm voices PrivBomb
                            // 36..38 (0x4D2950 @0x4D2D28 rand%3+36); the
                            // bit2-CLEAR (stand-off THROW) arm keeps PubBomb 32..35
                            // (@0x4D30C5 rand%4+32).
                            if (was_kind == 0x19 && s.order_area_small)
                                bark_id = 36 + static_cast<int>(rnd() % 3u);
                            queue_bark(bark_id, fem, ex, ey,
                                       "order complete");
                        }
                    }
                    // Assault resolution, survived branch
                    // (OnAssaultResolved 0x682980 - the end-of-mission
                    // handler): an AssaultPerson order leaving with its
                    // target still alive voices Man/WomanAssault AT the
                    // victim, in the victim's identity-bit voice. The
                    // killed branch rides the death flip above (the
                    // 0x38000000 kill mask covers any death during the
                    // mission). An externally recalled assault is
                    // indistinguishable from a landed one at this surface
                    // - the closest reading, like the 0x4DFCB0 grab split.
                    if (was_kind == 0x18 && s.order_target1 > 0 &&
                        s.order_target1 <= ents.size()) {
                        const std::size_t ti = s.order_target1 - 1;
                        const core::Entity& t = ents[ti];
                        if (t.alive && t.on_map()) {
                            int tx = 0, ty = 0;
                            entity_iso_pos(t, tx, ty);
                            const bool tfem = female_of(t, ti);
                            emit_voice(out, assault_rel_path(tfem, false),
                                       tfem, tx, ty, lis, "assault voice");
                        }
                    }
                    // Issue: the executor's opening line (or the generic
                    // Uh-Huh!/Ah-Ah! assignment ack) in the unit's voice.
                    if (now_kind >= 0 && e.alive) {
                        const OrderBarks* ob =
                            order_barks(static_cast<std::uint8_t>(now_kind));
                        if (ob != nullptr && ob->issue.valid())
                            queue_bark(ob->issue.pick(rnd()), female_of(e, i),
                                       ex, ey, core::order_name(cur->kind));
                    }
                }
            }
            // (gunfire plays per released shot from the OrderSystem
            // feed above — the old 0.8 s + 0.1*rand%8 cadence timer here,
            // which approximated the resolver's cooldown, is retired.)
            s.has_order = cur != nullptr;
            s.order_kind = cur != nullptr ? static_cast<std::uint8_t>(cur->kind)
                                          : std::uint8_t{0};
            s.order_area_small =
                cur != nullptr && (cur->flags & core::kOrderAreaSmall) != 0;
            s.order_target1 = cur != nullptr ? cur->target_index1 : 0;
        } else {
            s.has_order = false;
            s.order_target1 = 0;
        }

        s.valid = true;
        s.alive = e.alive;
        s.arrested = e.arrested;
        s.col = e.fine_col;
        s.row = e.fine_row;
        s.sx = e.sub_x;
        s.sy = e.sub_y;
    }

    // ---- racket flips (extortion success: perp line + owner capitulates) --
    if (grid != nullptr) {
        const std::vector<core::Cell>& cells = grid->cells();
        if (prev_racket_.size() != cells.size())
            prev_racket_.assign(cells.size(), -1);
        for (std::size_t c = 0; c < cells.size(); ++c) {
            const std::int8_t g = cells[c].racket_gang;
            if (!prime && g >= 0 && prev_racket_[c] < 0) {
                int cx = 0, cy = 0;
                cell_iso_pos(cells[c].fine_col, cells[c].fine_row, cx, cy);
                // Order12_ExtortBusiness exchange: Extort1..4 (the gang
                // perp - male stock walks) then the owner's OkWeak1..4
                // (success path). The owner entity is not tracked on the
                // cell, so their gender is the same deterministic identity
                // hash applied to the cell coordinate.
                queue_bark(25 + static_cast<int>(rnd() % 4u), false, cx, cy,
                           "extort");
                const bool owner_fem =
                    (((cells[c].fine_col * 31u) ^ cells[c].fine_row) & 1u) != 0;
                queue_bark(52 + static_cast<int>(rnd() % 4u), owner_fem, cx, cy,
                           "racket flip");
            }
            prev_racket_[c] = g;
        }
    }

    // ---- speech pump (SoundMgr_UpdateSpeech 0x6AC400) ----------------------
    // Fast-speed barks are silently dropped, never streamed (0x6AC400).
    if (!speech_ok_) speech_q_.clear();
    speech_busy_ = std::max(0.0, speech_busy_ - dt);
    while (speech_busy_ <= 0.0 && !speech_q_.empty()) {
        const QueuedBark b = speech_q_.front();
        speech_q_.pop_front();
        const double dx = static_cast<double>(b.x) - lis.x;
        const double dy = static_cast<double>(b.y) - lis.y;
        const int bdist = static_cast<int>(std::sqrt(dx * dx + dy * dy));
        if (bdist > kSpeechMaxDist) {
            // 0x6AC400 gate: distant barks are silently dropped, never
            // streamed. RA2-02 observability line (see emit_clip).
            if (snd_debug_enabled())
                std::printf(
                    "[snd] drop bark %d '%s' (%s) at (%d,%d) dist %d > max %d\n",
                    b.id, bark_name(b.id) != nullptr ? bark_name(b.id) : "?",
                    b.what, b.x, b.y, bdist, kSpeechMaxDist);
            continue;
        }
        float l, r;
        pan_gains(curve_.pan_cb(static_cast<int>(
                      (lis.x - static_cast<double>(b.x)) * lis.zoom)),
                  l, r);
        AudioEvent ev;
        ev.type = AudioEvent::Type::Bark;
        ev.bark_id = b.id;
        ev.female = b.female;
        ev.left = l;
        ev.right = r;
        ev.what = b.what;
        ev.ex = b.x;
        ev.ey = b.y;
        if (snd_debug_enabled())
            std::printf("[snd] bark %d '%s' [%s] (%s) at (%d,%d)\n", b.id,
                        bark_name(b.id) != nullptr ? bark_name(b.id) : "?",
                        b.female ? "F" : "M", b.what, b.x, b.y);
        out.push_back(std::move(ev));
        // Nominal busy window until the app reports the real sample length.
        speech_busy_ = 1.0;
        break;
    }

    // ---- looping voices (engines / sirens; 0x6A89D0 classes
    // 8/0xC/0xD) -------------------------------------------------------------
    loops_.clear();
    if (!lis.paused) {
        // A-02 police response states (the class-0xD siren rows). The recode
        // sim has no police vehicles yet, so the sirens anchor on the
        // responding OFFICER: an ArrestEscort order still converging on an
        // un-cuffed perp = pursuit (def 14); the custody march back to the
        // precinct (suspect arrested + escorted) = the precinct-scan siren
        // (def 69).
        std::vector<std::uint8_t> police_state(ents.size(), 0);
        for (std::size_t i = 0; i < ents.size(); ++i) {
            const core::Entity& e = ents[i];
            if (e.kind != core::EntityKind::Person || !e.on_map()) continue;
            if (e.arrested && e.escort_officer > 0 &&
                e.escort_officer <= ents.size())
                police_state[e.escort_officer - 1] = 2;
        }
        for (std::size_t i = 0; i < ents.size(); ++i) {
            const core::Entity& e = ents[i];
            if (e.kind != core::EntityKind::Person || !e.on_map()) continue;
            if (e.raw_tag < 17 || e.raw_tag > 20) continue;
            if (police_state[i] != 0) continue;
            const core::OrderQueue* q = world.orders().queue(i);
            const core::Order* cur = q != nullptr ? q->current() : nullptr;
            if (cur != nullptr && cur->kind == core::OrderKind::ArrestEscort)
                police_state[i] = 1;
        }
        struct Cand {
            std::uint32_t idx;
            int sample;
            int dist;
            int x, y;
            bool priority;   // sirens outrank footsteps for the voice slots
        };
        std::vector<Cand> cands;
        // 0x6AB330's roll, SoundMgr+10200: rand(), re-rolled once per 100 ms
        // in 0x6A5E40. Its own RNG: presentation only, it never touches the sim's.
        second_roll_s_ -= dt;
        if (second_roll_s_ <= 0.0) {
            second_roll_ = second_rng_.next_u32();
            second_roll_s_ = 0.1;
        }
        for (SecondVoice& v : second_voices_) v.left_s -= dt;
        second_voices_.erase(
            std::remove_if(second_voices_.begin(), second_voices_.end(),
                           [](const SecondVoice& v) { return v.left_s <= 0.0; }),
            second_voices_.end());
        for (std::size_t i = 0; i < ents.size(); ++i) {
            const core::Entity& e = ents[i];
            if (!e.on_map()) continue;
            int sample = -1;
            bool priority = false;
            if (e.raw_tag == 9 || e.raw_tag == 10) {
                // Class 9, the train head; class 10 carriages
                // have no row. Its rows outrank the generic vehicle rows.
                if (e.raw_tag == 9) {
                    // 0x6A89D0 asks for its def every update, and 0x6AB330
                    // refuses it while the slot's voice plays. So def 6, a loop,
                    // runs on through state 4 until state 0 stops it (def 18 only
                    // sounds if the slot was silent), and the one-shots hold def 6
                    // back until they end.
                    const int st = world.rail().train_state();
                    sample = train_state_sample(st);
                    if (st == 0)
                        train_loop_on_ = false;
                    else if (train_loop_on_)
                        sample = 6;
                }
            } else if (e.raw_tag == 8) {
                // Class 8, the tram: sample 0 while moving
                // (owner+79; the "person A" label is wrong).
                if (snaps_[i].moved_t < 0.35) sample = 0;
            } else if (e.kind == core::EntityKind::Person && police_state[i] != 0) {
                sample = police_state[i] == 1 ? kSampleSiren
                                              : kSampleSirenPrecinct;
                priority = true;
            } else if (e.kind == core::EntityKind::Vehicle && e.raw_tag == 12) {
                // VAN-SOUND-ROWS: class 0xC, the van (0x605EB0 writes +10 = 12).
                // 0x6A89D0 case 0xC: +79 == 0 stops the voice, +79 == 1 (the mover's
                // moving state, 0x6121F0 L497 / L595 / L615) asks for def 5, any other
                // state (4 / 6, held) for def 3. Moving within 0.35 s stands in for 1.
                if (snaps_[i].moved_t < 0.35)
                    sample = kSampleEngineStart;   // def 5, a one-shot asked for again
                else if (car_running(e))
                    sample = kSampleVehicleIdle;   // def 3
            } else if (e.kind == core::EntityKind::Vehicle &&
                       (snaps_[i].moved_t < 0.35 || car_running(e)))
                // class 0xD: +79 != 0 -> def 2, moving or held (case 0xD, ev+9 == 0:
                // the siren test fails for a car of no force, then def 2). It asked for
                // def 3 while held: that is the van's row.
                sample = kSampleVehicleDrive;
            // ev+9 == 1, the owner's second voice. Tram and train
            // run it whenever the owner is listed; a class-0xD car while its +79 is set
            // (VAN-SOUND-ROWS: the same stand-in as its first voice, moving or held;
            // case 0xD's ev+9 == 1 arm asks for def 4 on +79 alone).
            int second = -1;
            if (e.raw_tag == 8)
                second = kSampleTramBell;   // def 1
            else if (e.raw_tag == 9)
                second = 16;
            else if (e.raw_tag == 13 && e.kind == core::EntityKind::Vehicle &&
                     (snaps_[i].moved_t < 0.35 || car_running(e)))
                second = 4;
            if (sample < 0 && second < 0) continue;
            int ex = 0, ey = 0;
            entity_iso_pos(e, ex, ey);
            const double dx = static_cast<double>(ex) - lis.x;
            const double dy = static_cast<double>(ey) - lis.y;
            const int dist = static_cast<int>(std::sqrt(dx * dx + dy * dy));
            int base_vol, min_d, max_d, dop;
            const std::uint32_t owner = static_cast<std::uint32_t>(i);
            if (sample >= 0 && !clip_loops(sample)) {
                // Defs 14, 17 and 18 have loop byte 0, so they are one-shots
                // that retail asks for again when each ends: 0x6A89D0's siren arm
                // latches ev+10 |= 0x10 until the voice is over, the train's arm
                // just repeats the request. Live, def 14 started with loop = 0.
                // Reduction: state 0 stops retail's train voice at once, the
                // recode's clip plays out.
                if (!first_voice_busy(owner))
                    request_second_voice(out, owner, sample, ex, ey, dist, lis);
                sample = -1;
            }
            if (sample >= 0 && first_voice_busy(owner)) sample = -1;
            if (sample >= 0) {
                clip_def(sample, base_vol, min_d, max_d, dop);
                // CullOffscreenEvents equivalent
                if (dist <= max_d)
                    cands.push_back({owner, sample, dist, ex, ey, priority});
                if (e.raw_tag == 9) train_loop_on_ = dist <= max_d;
            }
            if (second >= 0)
                request_second_voice(out, static_cast<std::uint32_t>(i), second, ex, ey,
                                     dist, lis);
        }
        // Construction beds at developing lots (rows;
        // ConstructionSounds_Load 0x702270 - see the header note).
        // A cell under NEW CONSTRUCTION (works_state 4: lot-churn develops
        // + order builds, 0x556110's push 4) hosts a looping raw picked by
        // the cell-identity hash; sites join the ordinary loop budget as
        // non-priority candidates keyed 0x80000000 | cell index (disjoint
        // from every entity key). Fire-shared repair states 1..3 stay
        // silent - a burning building must not hammer.
        if (grid != nullptr) {
            const std::vector<core::Cell>& cells = grid->cells();
            for (std::size_t c = 0; c < cells.size(); ++c) {
                const core::Cell& cell = cells[c];
                if (cell.works_state != 4 || cell.works_weeks == 0) continue;
                int cx = 0, cy = 0;
                cell_iso_pos(cell.fine_col, cell.fine_row, cx, cy);
                const double dx = static_cast<double>(cx) - lis.x;
                const double dy = static_cast<double>(cy) - lis.y;
                const int dist =
                    static_cast<int>(std::sqrt(dx * dx + dy * dy));
                const int sample =
                    kSampleConstructionBase +
                    static_cast<int>(
                        ((static_cast<std::uint32_t>(cell.fine_col) * 31u) ^
                         cell.fine_row) %
                        static_cast<std::uint32_t>(kConstructionRawCount));
                int base_vol, min_d, max_d, dop;
                clip_def(sample, base_vol, min_d, max_d, dop);
                if (dist > max_d) continue;
                cands.push_back({0x80000000u | static_cast<std::uint32_t>(c),
                                 sample, dist, cx, cy, false});
            }
        }
        std::sort(cands.begin(), cands.end(), [](const Cand& a, const Cand& b) {
            if (a.priority != b.priority) return a.priority;
            return a.dist < b.dist;
        });
        if (cands.size() > static_cast<std::size_t>(kMaxLoops))
            cands.resize(static_cast<std::size_t>(kMaxLoops));
        for (const Cand& c : cands) {
            int base_vol, min_d, max_d, dop;
            clip_def(c.sample, base_vol, min_d, max_d, dop);
            const int vol = attenuate_volume(base_vol, c.dist, min_d, max_d);
            if (vol < 0) continue;
            float l, r;
            pan_gains(curve_.pan_cb(static_cast<int>(
                          (lis.x - static_cast<double>(c.x)) * lis.zoom)),
                      l, r);
            LoopWant w;
            w.entity = c.idx;
            w.sample = c.sample;
            w.left = curve_.vol_gain(vol) * l;
            w.right = curve_.vol_gain(vol) * r;
            // Doppler (0x6AABD0 step 2): d = (dist - prevDist) * dopplerByte,
            // clamped +-400; freq = 22050 + ((dist * d) >> 12). Cell-keyed
            // sites (construction beds) carry no snap and no doppler - the
            // emitter never moves.
            if (c.idx < snaps_.size()) {
                Snap& s = snaps_[c.idx];
                if (dop != 0 && s.prev_dist >= 0) {
                    const int d =
                        std::clamp((c.dist - s.prev_dist) * dop, -400, 400);
                    const int freq = 22050 + ((c.dist * d) >> 12);
                    w.freq_ratio = std::clamp(
                        static_cast<float>(freq) / 22050.0f, 0.5f, 2.0f);
                }
                s.prev_dist = c.dist;
            }
            if (snd_debug_enabled()) {
                bool had = false;
                for (const LoopWant& p : prev_loops_)
                    if (p.entity == w.entity && p.sample == w.sample) had = true;
                if (!had)
                    std::printf("[snd] loop+ ent %u sample %d gain %.2f/%.2f\n",
                                w.entity, w.sample, w.left, w.right);
            }
            loops_.push_back(w);
        }
    }
    if (snd_debug_enabled()) {
        for (const LoopWant& p : prev_loops_) {
            bool still = false;
            for (const LoopWant& w : loops_)
                if (w.entity == p.entity && w.sample == p.sample) still = true;
            if (!still)
                std::printf("[snd] loop- ent %u sample %d\n", p.entity, p.sample);
        }
        prev_loops_ = loops_;
    }

    // ---- ambient beds (UX9-02: the AmbientDef consumer) --------------------
    update_ambient_beds(out, lis, dt);

    primed_ = true;
    return out;
}

// UX9-02 - the ambient sound bed, closing the last soundscape gap: Sound.dat's
// 60-byte AmbientDef table was parsed (assets/sound_dat.h) and never consumed,
// leaving the city silent between positional loops.
//
// RETAIL ADJUDICATION (the item asks for it; faithful, not invented -
// every claim reads from the decompiled corpus):
//   * SoundMgr_BuildAmbientSources 0x6AB490 allocates ONE persistent runtime
//     emitter per 60-byte def at Sound.dat load; the stock file carries
//     exactly TWO, binding 36-byte clip rows 7 and 8 (2.35 s / 1.54 s hums,
//     non-looping: both rows carry loop byte 0).
//   * The master update 0x6A5E40 re-appends one event node per emitter into
//     the live event list every rebuild sweep with ZEROED world coordinates,
//     and the cull pass 0x6A7DB0 skips owner-carrying nodes: the beds are
//     CITY-GLOBAL - no position, no distance attenuation, no camera-zone
//     keying, no cell filter. (coverage_11's "Sound_AmbientCellFilter"
//     0x6AC6D0 is re-identified as the per-weapon
//     animation discharge gate; the corpus has no ambient zone map.)
//   * The class-0x25 arm of SoundMgr_UpdateEntitySound 0x6A89D0 is the
//     scheduler: when the bed's voice is idle and its deadline has passed it
//     re-rolls volume/pitch/pan and re-fires the clip as a plain one-shot,
//     then arms the next deadline at now + def[13] + rand()%def[14] ms
//     (stock 5000/10000 = a hum every 5-15 s per bed). No crossfade, no bed
//     switching - both beds run for the whole session.
//   * Per-fire rolls (same arm, only when min != max): the event VOLUME word
//     rolls in [def[1],def[2]) = [100,1500) linear units through the Log.dat
//     curve (~-61..-19 dB - a quiet wash under the positional layer); the
//     PAN rolls in [def[5],def[6]) DirectSound centibels (bed 0 spans the
//     full stereo field, bed 1 [-1000,10000) sits right-of-centre); the
//     stock pitch bounds are pinned 22050/22050 so pitch never rolls (the
//     0x6AC800 ctor seeds the word at 22050).
//   * AmbientSource_UpdateDrift 0x6AC9D0 (the 100 ms pan/pitch/volume
//     random-walk between the same bounds) exists but is DORMANT for the
//     shipped data: all six step/flip-period fields (raw[7..12]) are zero
//     and the walk only moves on a nonzero step. The audible retail
//     mechanism is the re-fire re-roll above.
//   * No day-cycle arm: nothing in the 0x6A series reads clock state
//     And records no weather/ambient system beyond
//     props/boats/trains. Beds run whenever the city runs.
//
// RECODE MAPPING: each fire goes through the ordinary one-shot AudioEvent
// path (app: play_panned -> the SFX mixer gain + SP_SOUND gate, like every
// other clip), with the rolled volume mapped through the same Log.dat curve
// and the rolled pan applied verbatim (it is already DirectSound pan
// centibels). One documented DEVIATION: retail's GetTickCount cadence runs
// through pause; the recode holds the bed clock while paused, matching the
// QA-pinned convention that presentation audio (entity loops, the combat
// cadence) falls silent in pause. Fast-forward stays wall-clock like retail.
// Presentation-only by construction: wall-clock dt, a dedicated RNG, zero
// sim reads - determinism digests unaffected.
void SoundEventService::update_ambient_beds(std::vector<AudioEvent>& out,
                                            const SoundListener& lis,
                                            double dt) {
    if (dat_ == nullptr || dat_->ambients().empty()) return;
    const std::vector<assets::AmbientDef>& defs = dat_->ambients();
    if (beds_.size() != defs.size()) beds_.assign(defs.size(), AmbientBed{});
    if (lis.paused) return;   // hold the clock and every deadline with it
    bed_clock_s_ += dt;
    for (std::size_t i = 0; i < beds_.size(); ++i) {
        const assets::AmbientDef& d = defs[i];
        AmbientBed& b = beds_[i];
        if (bed_clock_s_ < b.next_fire_s) continue;
        // Arm the next deadline first (0x6A89D0: now + base + rand()%mod;
        // the retail rand() clone keeps the roll idiom bit-for-bit). The
        // 100 ms floor is -style hygiene only: a corrupt def with
        // zero/negative cadence fields must not re-fire every frame.
        const std::uint32_t mod =
            d.refire_rand_ms() > 0
                ? static_cast<std::uint32_t>(d.refire_rand_ms())
                : 1u;
        const double wait_ms = std::max(
            100.0, static_cast<double>(std::max(0, d.refire_base_ms())) +
                       static_cast<double>(bed_rng_.next_u32() % mod));
        b.next_fire_s = bed_clock_s_ + wait_ms / 1000.0;
        const int clip = d.clip_index();
        if (clip < 0 || !dat_->valid_clip(static_cast<std::size_t>(clip)))
            continue;
        // Re-rolls (0x6A89D0 LABEL_202 shape: roll only when min != max;
        // equal bounds hold the initial value - volume starts at def[1],
        // pan at centre, exactly the 0x6AB490/0x6AC800 initial state).
        int vol_word = d.vol_roll_min();
        if (d.vol_roll_max() > d.vol_roll_min())
            vol_word += static_cast<int>(
                bed_rng_.next_u32() %
                static_cast<std::uint32_t>(d.vol_roll_max() -
                                           d.vol_roll_min()));
        int pan_cb = 0;
        if (d.pan_roll_max() > d.pan_roll_min())
            pan_cb = d.pan_roll_min() +
                     static_cast<int>(bed_rng_.next_u32() %
                                      static_cast<std::uint32_t>(
                                          d.pan_roll_max() -
                                          d.pan_roll_min()));
        const float gain = curve_.vol_gain(vol_word);
        float l, r;
        pan_gains(pan_cb, l, r);
        AudioEvent ev;
        ev.type = AudioEvent::Type::Clip;
        ev.sample = clip;
        ev.left = gain * l;
        ev.right = gain * r;
        ev.what = "ambient bed";
        if (snd_debug_enabled())
            std::printf(
                "[snd] ambient bed %zu clip %d vol %d pan %d cb gain "
                "%.3f/%.3f next %.1fs\n",
                i, clip, vol_word, pan_cb, ev.left, ev.right,
                b.next_fire_s - bed_clock_s_);
        out.push_back(std::move(ev));
    }
}

}  // namespace goc::game
