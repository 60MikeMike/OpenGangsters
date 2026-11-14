// Sound\Sound.dat - the packed sound-clip archive (loader sub_6A57B0).
// Layout (byte-exact vs the install):
//   0x00  0x34-byte header (RAM tiers + mixer params); u32 nClips at +0x20,
//         u32 nPositional at +0x30.
//   0x34  nClips x 36-byte clip records:
//         +0x00 offset, +0x04 length, +0x08 index, +0x0C flags/priority,
//         +0x10 base volume (0..4999 linear units -> Log.dat curve),
//         +0x14 max audible distance px, +0x18 min (full-volume) distance px,
//         +0x1C doppler factor byte (0 = no pitch shift),
//         +0x20 replay/loop period; then nPositional x 60-byte ambient configs.
//   then  contiguous raw PCM: 16-bit signed mono, 22050 Hz.
// The 75 stock clips tile the file exactly from the end of the tables to EOF.
//
// Data\Log.dat is the companion 5000-entry s16 pan/attenuation curve
// curve[i] = clamp(trunc(3600 * log10(i / 5000)), -10000, 0)
// DirectSound centibels, consumed by SoundEvent_UpdatePitchPan (0x6AABD0).
#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace goc::assets {

struct SoundClip {
    std::uint32_t index = 0;
    std::uint32_t flags = 0;         // +0x0C priority/category word
    std::int32_t base_vol = 2000;    // +0x10 linear volume units (0..4999)
    std::int32_t max_dist = 1070;    // +0x14 cull distance (world px)
    std::int32_t min_dist = 535;     // +0x18 full-volume distance (world px)
    std::int32_t doppler = 0;        // +0x1C doppler factor (0 = none)
    std::int32_t period = 0;         // +0x20 replay/loop period
    std::vector<std::int16_t> pcm;   // s16 mono
};

// One 60-byte ambient-emitter definition (the two trailing records). Field
// map verified against the decompiled consumers - SoundMgr_BuildAmbientSources
// 0x6AB490 (the def->runtime-emitter copy table), the class-0x25 arm of
// SoundMgr_UpdateEntitySound 0x6A89D0 (the re-fire scheduler + re-roll) and
// SoundEvent_UpdatePitchPan 0x6AABD0 (class-37 owners feed freq/pan directly)
// - joined onto the dump of the shipped pair
// {id, 100, 1500, 22050, 22050, -10000|-1000, 10000, 0 x6, 5000, 10000}:
//   raw[0]     u16 id (the 36-byte clip row this bed plays; stock 7/8, both
//              short traffic hums) + u8 flag at +0x02 (event priority, 10).
//   raw[1..2]  VOLUME-roll bounds: each re-fire rolls the event volume word
//              in [min,max) - linear 0..4999 units through the Log.dat
//              centibel curve (runtime +0x20/+0x22 -> ev+0x0C -> curve).
//   raw[3..4]  pitch-roll bounds Hz (stock 22050/22050: equal bounds are
//              never re-rolled; the ctor 0x6AC800 pins the word at 22050).
//   raw[5..6]  PAN-roll bounds in DirectSound pan centibels -10000..+10000
//              (runtime +0x4C/+0x48 -> +0x44 -> SetPan params[1] verbatim).
//   raw[7..12] drift steps + rand()%period flip divisors for the 100 ms
//              pan/pitch/volume random-walk (AmbientSource_UpdateDrift
//              0x6AC9D0) - ALL ZERO in the shipped file, so the walk is
//              dormant; the audible mechanism is the re-fire re-roll.
//   raw[13..14] re-fire cadence: next deadline = now + raw[13] +
//              rand()%raw[14] ms (stock 5000/10000 = a hum every 5-15 s).
struct AmbientDef {
    std::array<std::int32_t, 15> raw{};

    int clip_index() const { return raw[0] & 0xFFFF; }
    int flag() const { return (raw[0] >> 16) & 0xFF; }
    int vol_roll_min() const { return raw[1]; }
    int vol_roll_max() const { return raw[2]; }
    int pitch_roll_min() const { return raw[3]; }
    int pitch_roll_max() const { return raw[4]; }
    int pan_roll_min() const { return raw[5]; }
    int pan_roll_max() const { return raw[6]; }
    int refire_base_ms() const { return raw[13]; }
    int refire_rand_ms() const { return raw[14]; }
};

class SoundDat {
public:
    static std::optional<SoundDat> parse(const std::vector<std::uint8_t>& bytes);
    static std::optional<SoundDat> load(const std::string& path);

    int sample_rate() const { return rate_; }
    std::size_t size() const { return clips_.size(); }
    const SoundClip& clip(std::size_t i) const { return clips_[i]; }
    bool valid_clip(std::size_t i) const { return i < clips_.size(); }
    const std::vector<AmbientDef>& ambients() const { return ambients_; }

private:
    std::vector<SoundClip> clips_;
    std::vector<AmbientDef> ambients_;
    int rate_ = 22050;
};

// (The companion Data\Log.dat loader lives in game/sound_events.h -
// LogCurve - beside the pan/attenuation consumers.)

}  // namespace goc::assets
