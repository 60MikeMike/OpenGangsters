// RNG service behind an interface, default modern PRNG now, with a
// drop-in slot for a 1:1 clone of the original LCG if exact parity is ever needed.
#pragma once

#include <cstdint>

namespace goc::core {

class IRng {
public:
    virtual ~IRng() = default;
    virtual std::uint32_t next_u32() = 0;
    virtual void seed(std::uint32_t s) = 0;

    // GOCS v13 save hooks (save_state.cpp): exact engine-state capture.
    // seed() folds a 32-bit value through a mixer, so no seed can reproduce
    // a mid-stream position — saves must carry the raw state word. Default:
    // no serializable state (scripted test rigs); such streams are simply
    // not captured.
    virtual bool capture_state(std::uint64_t& out) const {
        (void)out;
        return false;
    }
    virtual bool restore_state(std::uint64_t s) {
        (void)s;
        return false;
    }

    // Uniform in [0, bound) using unbiased rejection.
    std::uint32_t below(std::uint32_t bound);
};

// Default engine RNG: SplitMix64-seeded xorshift. Deterministic per seed but NOT
// bit-compatible with the 1998 LCG (that's a later parity concern).
class DefaultRng final : public IRng {
public:
    explicit DefaultRng(std::uint32_t seed_value = 0x9E3779B9u);
    std::uint32_t next_u32() override;
    void seed(std::uint32_t s) override;
    bool capture_state(std::uint64_t& out) const override {
        out = state_;
        return true;
    }
    bool restore_state(std::uint64_t s) override {
        // xorshift64* never reaches 0; a zeroed word (hand-built save) takes
        // the same guard constant seed() uses.
        state_ = s ? s : 0x9E3779B97F4A7C15ull;
        return true;
    }

private:
    std::uint64_t state_;
};

// 1:1 clone of the original's rand() (sub_712500, the MSVC CRT LCG):
//   state = state*214013 + 2531011; return (state >> 16) & 0x7FFF.
// Use where bit-parity with the 1998 sim matters (economy drift, city gen).
class Msvc1998Rng final : public IRng {
public:
    explicit Msvc1998Rng(std::uint32_t seed_value = 1u) : state_(seed_value) {}
    std::uint32_t next_u32() override {
        state_ = state_ * 214013u + 2531011u;
        return (state_ >> 16) & 0x7FFFu;
    }
    void seed(std::uint32_t s) override { state_ = s; }
    bool capture_state(std::uint64_t& out) const override {
        out = state_;
        return true;
    }
    bool restore_state(std::uint64_t s) override {
        state_ = static_cast<std::uint32_t>(s);
        return true;
    }

private:
    std::uint32_t state_;
};

}  // namespace goc::core
