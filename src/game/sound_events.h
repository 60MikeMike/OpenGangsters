// Authentic sound events - the game-layer port of the original's positional
// sound-EVENT engine (SoundMgr, dword_7C0040) and speech/bark picker, built
// from the deep-RE corpus. Two halves live here:
//   1. The RE'd DATA: Speech_BarkNameTable 0x6AC060 (bark id 2..75 -> wav
//      name), PlayOrderRefusedSpeech 0x5BBEE0 (reason -> NotEnough* name),
//      the per-order sub_401F32 bark call table, Sound_PlayCombatOneShot
//      0x6ABCA0 def indices, SoundMgr_UpdateEntitySound 0x6A89D0 entity-class
//      -> Sound.dat sample rows, the Data\Log.dat 5000-entry s16 centibel
//      curve and the exact pan (0x6AABD0) + linear min/max-distance
//      attenuation (0x6A99B0) math.
//   2. SoundEventService: observes the World's public state each frame and
//      emits playback commands (the app maps them onto the platform device):
//      camera-gated speech queue (0x6ABEA0/0x6AC400: <= 3 slots, one bark at
//      a time, only within 535 px and at game speed <= 1), order-transition
//      barks, the executors' refusal/fail branches (wave-17: 0x5BBEE0
//      reasoned refusal voices + the NotPaying/NoBribe/... fail barks off
//      the OrderSystem feedback surfaces), kill gunshot/scream/death-voice,
//      arrest Freeze/GotMe, racket-flip exchanges, sustained combat gunfire,
//      and looping engine/footstep voices with doppler - culled off-camera
//      like SoundMgr_CullOffscreenEvents.
#pragma once

#include <cmath>
#include <cstdint>
#include <deque>
#include <optional>
#include <string>
#include <vector>

#include "assets/sound_dat.h"
#include "core/orders/orders.h"
#include "core/sim/world.h"

namespace goc::game {

// ---- bark vocabulary (0x6AC060) ---------------------------------------------
inline constexpr int kBarkFirst = 2;
inline constexpr int kBarkLast = 75;
// wav base name for a bark id; nullptr outside 2..75 (ids 0/1 unused).
const char* bark_name(int id);
// "Samples/Male/<name>.wav" | "Samples/Female/<name>.wav"; "" if id invalid.
std::string bark_rel_path(int id, bool female);

// ---- order-refused speech (0x5BBEE0) ----------------------------------------
// reason is the original's negative order-cost code (-12..-1); -9/-4 and
// anything else return nullptr (the exe's switch skips them too).
const char* refusal_name(int reason);
std::string refusal_rel_path(int reason, bool female);

// Gendered death voice (OnPersonDied 0x680810 family). The GOG install ships
// Woman*.wav (the RE doc's "Women*" reading does not match the shipped rip).
std::string death_rel_path(bool female);

// Assault-resolution voices (OnAssaultResolved 0x682980,
//): the VICTIM's line at the end of an assault mission -
// Man/WomanKillAssault when the target died (retail kill mask
// desc[0x24] & 0x38000000), Man/WomanAssault when they survived; gender =
// the victim's identity bit (desc[0x28] & 1). Shipped names are Woman*
// (the same orig-quirk fix as the death voice).
std::string assault_rel_path(bool female, bool killed);

// ---- person gender (A-01) ----------------------------------------------------
// The original keys every voice on the person's identity bit0 (bark
// gender = `entity flags & 1`, death voice = `person+0x28 & 1`). The recode
// models it as the ADDITIVE `Entity::gender` field (0 unauthored / 1 male /
// 2 female): an authored value wins; unauthored persons derive a
// DETERMINISTIC stand-in - police (tags 17-20) and gang units stay male (the
// rip ships the police lines male-only: Female\ lacks Freeze/Raid2; the stock
// gang walks are male), civilians split ~50/50 on a stable identity hash
// (id ^ appearance GROUP - packs 4 variants per
// group). The human leader is overridden via DEFAULT_GENDER through
// SoundEventService::set_human_leader_female.
bool person_female(const core::Entity& e);

// ---- order kind -> bark picks (the 0x401F32 call-site table) ----------------
// The original varies each phrase with `abs(rand()) % count + base`.
struct BarkPick {
    std::uint8_t base = 0;    // first bark id (0 = no bark)
    std::uint8_t count = 0;   // number of alternates
    bool valid() const { return base != 0 && count != 0; }
    int pick(std::uint32_t r) const { return base + static_cast<int>(r % count); }
};

struct OrderBarks {
    std::uint8_t kind;    // core::OrderKind numeric value (original enum ids)
    BarkPick issue;       // spoken when the order is taken
    BarkPick complete;    // spoken at the destination/exchange
    // ([success-path] rows closed): the executor's
    // REFUSED/FAILED branch — NotPaying 56..59 / NoBribe 65 / NoRecruit
    // 67..68 / NoKidnap 69 / HuhNoWay 70..73 / PubFail 39 per the 0x401F32
    // call sites, driven by the OrderSystem's failure feedback. {0,0} =
    // the corpus pins no fail bark for the kind (fails stay telegram-only).
    BarkPick fail;
};
// Table row for an order kind, or nullptr for silent kinds (Stand, desk
// orders 0x24+). Rows are data from the RE'd executor call sites; the
// remaining unobservable branches are flagged in the .cpp comments.
const OrderBarks* order_barks(std::uint8_t kind);

// Issue-acknowledgement grunts (GangAI_AssignTeamsToMissions 0x6DA6D0 /
// GatherMissionPersons 0x6DA370): "Uh-Huh!" / "Ah-Ah!".
inline constexpr BarkPick kBarkAck{8, 2};

// ---- combat one-shots -> Sound.dat def indices (0x6ABCA0 et al.) ------------
inline constexpr int kDefScreamMale = 48;      // category 1 (male)
inline constexpr int kDefScreamFemale = 64;    // category 1 (female)
inline constexpr int kDefBodyFallA = 67;       // category 2
inline constexpr int kDefBodyFallB = 68;
inline constexpr int kDefGunshotBase = 51;     // category 4: pistol spread 51..56
inline constexpr int kDefGunshotCount = 6;
// Category 5 pair 57/58 - also the 0x6A89D0 person gunshot of a shooter
// with the +0x28 GENDER bit (the old "tommy-gun" label misread it).
inline constexpr int kDefTommyBase = 57;
inline constexpr int kDefTommyCount = 2;
inline constexpr int kDefRicochet = 45;        // category 6
// The 0x6ABCA0 category pick (-1 = none); 0x4E0220's bark base.
int combat_one_shot_def(int category, core::IRng& rng);
// 0x6A89D0's gang melee rows: 4 / 5 bat, club ->
// 49 + (rand&1 == 0); 11 knife -> 65 + (rand&1 == 0); 0 fists -> rand&1 ? 48
// : 64; other sets none. The throw row is 48 for any set.
int melee_row_def(int anim_set, core::IRng& rng);
// Class 9 is the TRAIN (the census's "person B"): this+372 =
// RailSystem::TrainState. 0 dwell silent, 1 -> 17, 2 / 3 -> 6, 4 -> 18.
int train_state_sample(int state);
inline constexpr int kBarkNoPleaseBase = 45;   // NoPlease1..3 (rand%3+45)
// The tommy gun's loop pair and their burst tails.
inline constexpr int kDefTommyLoopA = 42;      // tail 43
inline constexpr int kDefTommyLoopB = 60;      // tail 61
inline constexpr int kDefTommyTailA = 43;
inline constexpr int kDefTommyTailB = 61;
inline constexpr double kTommyTailGapS = 1.0;  // recorded reduction (.cpp)
int weapon_layer_def(int raw_tag, int weapon, std::uint32_t r);
int tommy_tail_def(int loop_def);
inline constexpr int kDefGunshotAltA = 39;     // Sound_PlayGunshotAt 0x6ABB70
inline constexpr int kDefGunshotAltB = 40;
// Both "explosion" defs are the cell violence
// event's (Cell_OnViolenceEvent 0x524820): bomb (fireKind 1) and molotov
// (2) blasts play def 46 via Sound_PlaySample46At 0x6ABC40(96x, 96y,
// 10000) — the extra arg read as the RADIUS override, the doc's reading
// (the def's own max is 1070; the 10000 px reach matches the long-range
// family 39/40/74) — and the torch/incendiary (fireKind 3) plays def 74
// via Sound_PlaySample74At 0x6ABBE0 at the §2.2 step-2 parameter pick.
inline constexpr int kDefExplosion = 74;       // Sound_PlaySample74At 0x6ABBE0
inline constexpr int kDefSample46 = 46;        // Sound_PlaySample46At 0x6ABC40
inline constexpr int kBlastRadiusPx = 10000;   // 0x6ABC40's a4 at 0x524820

// ---- entity class -> Sound.dat sample rows (0x6A89D0) -----------------------
// The continuous entity-sound state machine (engines, sirens, footsteps,
// per-weapon fire) kept as data: the service consumes the observable subset
// and tests bounds-check every referenced def index against Sound.dat.
struct EntitySoundRow {
    std::uint8_t entity_class;   // entity +0x0A class byte
    std::int16_t sample;         // Sound.dat 36-byte def index
    const char* condition;       // decompiled sub-state (documentation)
};
extern const EntitySoundRow kEntitySoundTable[];
extern const std::size_t kEntitySoundTableSize;

// Observable-state rows the service drives directly (A-02: the previously
// dormant class-0xC/0xD rows are wired to the observable sim states - see
// the loop/one-shot sections in the .cpp).
inline constexpr int kSampleTramBell = 1;        // class 8, the second voice
inline constexpr int kSampleVehicleDrive = 2;    // class 0xD (car), owner+79 != 0
inline constexpr int kSampleVehicleIdle = 3;     // class 0xC (van), owner+79 held (4 / 6)
inline constexpr int kSampleEngineStart = 5;     // class 0xC (van), owner+79 == 1 (moving)
inline constexpr int kSampleSiren = 14;          // class 0xD, siren condition
inline constexpr int kSampleHorn = 21;           // class 0xD, +88 == 6/7
inline constexpr int kSampleSirenPrecinct = 69;  // class 0xD, precinct scan

// ---- construction-site loops (wave-18; rows) ---------------
// ConstructionSounds_Load 0x702270 loads the five
// Sound\*.raw beds - Bulldozer, Saw, Hammering, Excavator, Jackhammer, in
// that order - as static DSBuffers (loader 0x733460: headerless mono s16
// 22050) plus TWO DuplicateSoundBuffer copies each (15 slots), created at
// session bring-up 0x72BA90 and freed on load 0x703BC0. The corpus pins
// the pool, not the per-site pick (the playing consumer is un-RE'd); the
// recode plays them as positional loops at cells under NEW CONSTRUCTION
// (works_state 4 - lot-churn develops + order builds; the fire-shared
// repair states 1..3 stay silent so a burning building never hammers),
// selected per site by the deterministic cell-identity hash - the racket
// owner-hash convention - and bounded by the ordinary loop-voice budget
// (the 15-slot duplicate structure is DirectSound buffer residency, not a
// concurrency rule; the recode's per-voice streams absorb it). Synthetic
// sample ids outside the Sound.dat def range route the app's buffer
// resolver at the raw files; the distance profile is the def 70..73
// family row (2000/535/107 - associates those defs with
// embedded construction copies: def 71's byte length == Jackhammer.raw).
inline constexpr int kSampleConstructionBase = 0x100;
inline constexpr int kConstructionRawCount = 5;
inline constexpr bool is_construction_sample(int s) {
    return s >= kSampleConstructionBase &&
           s < kSampleConstructionBase + kConstructionRawCount;
}
// "Sound/<name>.raw" for slot i (the 0x702270 load order); "" outside 0..4.
std::string construction_raw_rel(int i);

// ---- Log.dat pan/attenuation curve (0x6AABD0 / dynamic answer A3) -----------
struct LogCurve {
    std::vector<std::int16_t> v;   // 5000 centibel entries, -10000..0
    bool valid() const { return v.size() == 5000; }
};
std::optional<LogCurve> load_log_curve(const std::string& path);
std::optional<LogCurve> parse_log_curve(const std::vector<std::uint8_t>& bytes);
// The shipped file's exact shape: clamp(trunc(3600*log10(i/5000)), -10000, 0).
LogCurve synth_log_curve();

// pan(rel) = sign(rel) * curve[4999 - min(20*|rel|, 4999)]  (centibels; rel is
// the emitter's screen-relative x offset in px, original 640-wide view space).
int pan_centibels(const LogCurve& c, int rel_pan);

// Linear min/max-distance ramp (0x6A99B0, exact integer math):
//   dist >  max_dist -> -1 (cull, don't play)
//   dist <= min_dist -> base_vol
//   else               base_vol - (base_vol * (((dist-min)<<8)/(max-min)) >> 8)
int attenuate_volume(int base_vol, int dist, int min_dist, int max_dist);

// DirectSound centibels (-10000..0) -> linear gain 0..1.
inline float centibels_to_gain(int cb) {
    if (cb <= -10000) return 0.0f;
    if (cb >= 0) return 1.0f;
    return std::pow(10.0f, static_cast<float>(cb) / 2000.0f);
}

// Split a DirectSound pan into per-channel linear multipliers (positive pan
// attenuates the LEFT channel by that many centibels, negative the RIGHT).
void pan_gains(int pan_cb, float& left, float& right);

// Default def-table distances (Sound.dat 36-byte records, shared constants)
// and the speech audibility gate from SoundMgr_UpdateSpeech 0x6AC400.
inline constexpr int kDefaultMaxDist = 1070;
inline constexpr int kDefaultMinDist = 535;
inline constexpr int kSpeechMaxDist = 535;

// Convenience wrapper binding the curve to the pan/volume conversions.
class PanCurve {
public:
    static PanCurve from_file_or_synthetic(const std::string& path);
    static PanCurve synthetic();

    std::int16_t at(int i) const;         // clamped index 0..4999
    int pan_cb(int rel) const { return pan_centibels(c_, rel); }
    // Linear volume units (0..4999, the def base-volume scale) -> gain 0..1
    // through the log curve (Log.dat IS the game's linear->centibel map;
    // full scale 4999 = 0 cb = gain 1).
    float vol_gain(int vol) const;
    const LogCurve& curve() const { return c_; }

private:
    LogCurve c_;
};

// ---- the service -------------------------------------------------------------
// One playback command. `left`/`right` are final per-channel linear gains
// (attenuation x pan already applied).
struct AudioEvent {
    enum class Type : std::uint8_t {
        Clip,    // Sound.dat clip index in `sample`
        Bark,    // Samples\{Male,Female}\<bark_name(bark_id)>.wav
        Voice,   // loose wav at `rel_path` (ManDie/WomanDie)
        // Order-refused speech (PlayOrderRefusedSpeech 0x5BBEE0): `reason`
        // carries the -12..-1 code; streamed FLAT (retail plays it through
        // the object voice handle - no queue, no camera gate, no speed
        // gate; the app's play_refusal hold models the +0x33EC idle gate).
        Refusal,
    };
    Type type = Type::Clip;
    int sample = -1;
    int bark_id = 0;
    int reason = 0;              // Refusal: the 0x5BBEE0 reason code
    bool female = false;
    std::string rel_path;
    float left = 1.0f;
    float right = 1.0f;
    bool combat = false;         // a combat one-shot (label only: -
                                 // retail music never follows combat)
    const char* what = "";       // debug-log label (GOC_SND_DEBUG)
    int ex = 0, ey = 0;          // emitter iso world px (debug)
};

// Camera/listener state for one frame (iso world px focus = Camera::x/y).
struct SoundListener {
    float x = 0.0f, y = 0.0f;
    int view_w = 640, view_h = 480;
    float zoom = 1.0f;
    int speed_mult = 1;          // Scheduler tick scale (speech gate <= 1)
    bool paused = false;
};

// A looping positional voice the service wants alive this frame (engine /
// siren - the SoundMgr event-list equivalent). Keyed by entity index.
struct LoopWant {
    std::uint32_t entity = 0;
    int sample = -1;
    float left = 1.0f, right = 1.0f;
    float freq_ratio = 1.0f;     // doppler (0x6AABD0 step 2)
};

class SoundEventService {
public:
    static constexpr int kSpeechSlots = 3;   // SoundMgr +0x2810 queue depth
    static constexpr int kMaxLoops = 6;      // engine / siren voice cap

    void set_pan_curve(PanCurve c) { curve_ = std::move(c); }
    const PanCurve& pan_curve() const { return curve_; }
    // Sound.dat defs for per-clip volume/distance/doppler (nullable).
    void set_sound_dat(const assets::SoundDat* dat) { dat_ = dat; }
    // R6/A-01: DEFAULT_GENDER identity bit for the human gang's designated
    // boss - overrides person_female() for that one entity.
    void set_human_leader_female(bool f) { leader_female_ = f; }

    // Observe the world, advance the speech queue, refresh loop wants, and
    // return the one-shots to play this frame. `world` is only read; the
    // reference is non-const because World::orders() has no const accessor.
    std::vector<AudioEvent> update(core::World& world, const SoundListener& lis,
                                   double dt);

    // The app reports the started bark's length so the single speech channel
    // stays busy for its duration (SoundMgr +0x2804 handle equivalent).
    void on_bark_started(double seconds) { speech_busy_ = seconds; }

    // RE-findings C1: retail's
    // player-ordered card-kill EXECUTION — 0x680730's local branch — is
    // voice-only: ReportScreen_RemoveEntityFromArrays 0x50F510 →
    // Gang_HandleMemberDeath 0x6D8360 → SoundStream_open(Man/WomanDie) →
    // done flag; no Sound_PlayCombatOneShot in the body. The kill confirm
    // marks the victim (index + 1); the next death flip for that entity
    // skips the generic gunshot+scream approximation and keeps the voice.
    // Transient presentation state — never serialized.
    void note_card_kill(std::uint32_t index1) {
        card_kills1_.push_back(index1);
    }

    // SoundMgr stop-all 0x6ABA70 - the event lists, the
    // playing events and the speech queue (+0x2784 list, +16) go; the
    // speech channel is free again. The observation snapshots stay (the
    // next update only re-arms what is still happening).
    void stop_all() {
        speech_q_.clear();
        speech_busy_ = 0.0;
        loops_.clear();
        tommy_.clear();
        second_voices_.clear();
        train_loop_on_ = false;
    }
    // A session build (the shell's one session reset). The new
    // world shares nothing with the per-entity snapshots, which are keyed by
    // store index: drop them, the racket mirror and the pending C1 marks
    // along with everything stop_all drops, and prime again on the next
    // update. (The old scene-swap test was a changed cell count; every
    // generated city is 40x32, so a new session was diffed against the old
    // one and each index alive there and dead here "died" on frame one.)
    void reset() {
        stop_all();
        snaps_.clear();
        prev_racket_.clear();
        card_kills1_.clear();
        prev_loops_.clear();
        primed_ = false;
    }
    std::size_t queued_speech() const { return speech_q_.size(); }

    const std::vector<LoopWant>& loops() const { return loops_; }

    // Entity / cell anchor -> iso world px (the renderer's person-anchor
    // formula; the audio's world space matches the camera focus convention).
    static void entity_iso_pos(const core::Entity& e, int& x, int& y);
    static void cell_iso_pos(int fine_col, int fine_row, int& x, int& y);

private:
    struct Snap {
        bool valid = false;
        bool alive = true;
        bool arrested = false;
        bool has_order = false;
        std::uint8_t order_kind = 0;
        // The order's bit2 (kOrderAreaSmall) — the bomb success/
        // fail barks split on it (0x4D2950: bit2 SET = walk-in plant =
        // PrivBomb/PrivFail, bit2 CLEAR = stand-off throw =
        // PubBomb/PubFail).
        bool order_area_small = false;
        std::uint32_t order_target1 = 0;  // exchange counterpart (index + 1)
        bool arrival_played = false;
        std::uint16_t col = 0, row = 0;
        std::int8_t sx = 0, sy = 0;
        double moved_t = 1e9;        // seconds since the entity last moved
        int prev_dist = -1;          // doppler memory (0x6AABD0)
        double horn_cd = 0.0;        // blocked-vehicle horn cadence (A-02)
        bool was_moving = false;     // engine start edge detect (A-02)
    };
    struct QueuedBark {
        int id = 0;
        bool female = false;
        int x = 0, y = 0;
        const char* what = "";
    };

    // UX9-02: one city-global ambient bed (the AmbientDef consumer). Retail
    // model, adjudicated from the corpus (see the .cpp note): each 60-byte
    // def owns a persistent emitter whose clip re-fires as a plain one-shot
    // every refire_base + rand()%refire_rand ms at a freshly rolled volume
    // and stereo pan - no zone keying, no camera coupling, no day cycle,
    // no crossfade (both stock beds run whenever the city runs). State is
    // presentation-only: wall-clock dt, a dedicated RNG, zero sim reads.
    struct AmbientBed {
        double next_fire_s = 0.0;   // bed-clock deadline (0 = fire at boot)
    };
    void update_ambient_beds(std::vector<AudioEvent>& out,
                             const SoundListener& lis, double dt);

    void queue_bark(int id, bool female, int x, int y, const char* what);
    // Positional one-shot for a Sound.dat clip; culled beyond the def's max
    // distance (0x6A99B0 returns -1). Appends to `out` when audible.
    // `max_dist_override` > 0 replaces the def's max audible distance (the
    // 0x6ABC40 extra-arg radius, used by the blast emit).
    void emit_clip(std::vector<AudioEvent>& out, int sample, int x, int y,
                   const SoundListener& lis, bool combat, const char* what,
                   int max_dist_override = 0);
    // Positional loose-wav voice (the 068xxxx family: death + assault
    // lines). Retail streams these FLAT through the owner's voice handle;
    // the recode attenuates/pans them on the scream def's distances so
    // off-screen violence stays quiet — the documented death-voice
    // deviation, now shared by the assault voices.
    void emit_voice(std::vector<AudioEvent>& out, const std::string& rel,
                    bool female, int x, int y, const SoundListener& lis,
                    const char* what);
    void clip_def(int sample, int& base_vol, int& min_d, int& max_d,
                  int& doppler) const;
    void request_second_voice(std::vector<AudioEvent>& out, std::uint32_t owner, int def,
                              int x, int y, int dist, const SoundListener& lis);
    // Sound.dat byte +14, which 0x6AB330 turns into the voice's loop flag
    // (ev+10 |= 8). Without the file the old loops stand.
    bool clip_loops(int def) const;
    // A one-shot of slot 0 (defs 14, 17, 18) still playing on this owner:
    // 0x6AB330 refuses every other def while ev+10 & 1.
    bool first_voice_busy(std::uint32_t owner) const;
    // person_female() + the human-leader DEFAULT_GENDER override (by index).
    bool female_of(const core::Entity& e, std::size_t idx) const {
        if (leader_female_ && human_boss_index1_ == idx + 1) return true;
        return person_female(e);
    }
    std::uint32_t rnd() { return rng_.next_u32(); }

    PanCurve curve_ = PanCurve::synthetic();
    const assets::SoundDat* dat_ = nullptr;
    std::vector<Snap> snaps_;
    std::vector<std::int8_t> prev_racket_;
    std::deque<QueuedBark> speech_q_;
    double speech_busy_ = 0.0;
    // C1: victims (index + 1) whose next death flip is a silent execution.
    std::vector<std::uint32_t> card_kills1_;
    std::vector<LoopWant> loops_;
    // Shooters inside a tommy burst (the +0x0A bit-0x20 latch).
    struct TommyLatch {
        std::size_t shooter = 0;
        int def = 0;
        double idle_s = 0.0;
    };
    std::vector<TommyLatch> tommy_;
    // The second voices now playing (ev+10 bit 0), and 0x6AB330's shared roll.
    struct SecondVoice {
        std::uint32_t owner = 0;
        int def = 0;
        double left_s = 0.0;
    };
    std::vector<SecondVoice> second_voices_;
    bool train_loop_on_ = false;   // The train's slot 0 holds def 6
    std::uint32_t second_roll_ = 1;
    double second_roll_s_ = 0.0;
    std::vector<LoopWant> prev_loops_;   // GOC_SND_DEBUG membership diffing
    bool primed_ = false;
    bool speech_ok_ = true;
    bool leader_female_ = false;            // DEFAULT_GENDER
    std::uint32_t human_boss_index1_ = 0;   // refreshed per update
    core::Msvc1998Rng rng_{0x51D5EEDu};
    core::Msvc1998Rng second_rng_{0x2B7E151u};
    // UX9-02 ambient-bed state. Own RNG (the retail rand() clone, matching
    // the roll idiom bit-for-bit): the bed rolls must not perturb the
    // established bark/pick sequences fed by rng_.
    std::vector<AmbientBed> beds_;
    double bed_clock_s_ = 0.0;   // advances only while unpaused (.cpp note)
    core::Msvc1998Rng bed_rng_{0xA3B1E57u};
};

}  // namespace goc::game
