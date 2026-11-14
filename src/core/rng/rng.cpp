#include "core/rng/rng.h"

namespace goc::core {

std::uint32_t IRng::below(std::uint32_t bound) {
    if (bound == 0) return 0;
    // Unbiased: reject the top partial bucket.
    const std::uint32_t limit = 0xFFFFFFFFu - (0xFFFFFFFFu % bound);
    std::uint32_t r;
    do {
        r = next_u32();
    } while (r > limit);
    return r % bound;
}

DefaultRng::DefaultRng(std::uint32_t seed_value) { seed(seed_value); }

void DefaultRng::seed(std::uint32_t s) {
    // SplitMix64 to spread a 32-bit seed across the 64-bit state.
    std::uint64_t z = static_cast<std::uint64_t>(s) + 0x9E3779B97F4A7C15ull;
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    state_ = z ^ (z >> 31);
    if (state_ == 0) state_ = 0x9E3779B97F4A7C15ull;
}

std::uint32_t DefaultRng::next_u32() {
    // xorshift64*, take the high 32 bits.
    std::uint64_t x = state_;
    x ^= x >> 12;
    x ^= x << 25;
    x ^= x >> 27;
    state_ = x;
    return static_cast<std::uint32_t>((x * 0x2545F4914F6CDD1Dull) >> 32);
}

}  // namespace goc::core
