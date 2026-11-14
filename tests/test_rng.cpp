// RNG service: deterministic per seed, and below(n) stays in range + covers it.
#include <array>

#include "core/rng/rng.h"
#include "test_framework.h"

GOC_TEST(rng_is_deterministic_per_seed) {
    goc::core::DefaultRng a(12345);
    goc::core::DefaultRng b(12345);
    for (int i = 0; i < 1000; ++i) EXPECT_EQ(a.next_u32(), b.next_u32());
}

GOC_TEST(rng_below_in_range_and_covers) {
    goc::core::DefaultRng r(1);
    std::array<int, 6> hist{};
    for (int i = 0; i < 6000; ++i) {
        std::uint32_t v = r.below(6);
        EXPECT(v < 6);
        ++hist[v];
    }
    for (int i = 0; i < 6; ++i) EXPECT(hist[i] > 0);  // every bucket hit
}

// GOCS v13 save hook: capture_state/restore_state must resume the stream
// EXACTLY mid-flight (seed() cannot — it folds through a mixer), for both
// engines. A restored clone must replay the original's future verbatim.
GOC_TEST(rng_state_capture_resumes_stream_exactly) {
    {
        goc::core::DefaultRng a(987654321u);
        for (int i = 0; i < 137; ++i) a.next_u32();   // mid-stream position
        std::uint64_t st = 0;
        EXPECT(a.capture_state(st));
        std::array<std::uint32_t, 64> future{};
        for (auto& v : future) v = a.next_u32();
        goc::core::DefaultRng b(1u);                  // unrelated seed
        for (int i = 0; i < 9; ++i) b.next_u32();     // unrelated position
        EXPECT(b.restore_state(st));
        for (std::uint32_t v : future) EXPECT_EQ(b.next_u32(), v);
    }
    {
        goc::core::Msvc1998Rng a(0x1234u);
        for (int i = 0; i < 55; ++i) a.next_u32();
        std::uint64_t st = 0;
        EXPECT(a.capture_state(st));
        std::array<std::uint32_t, 32> future{};
        for (auto& v : future) v = a.next_u32();
        goc::core::Msvc1998Rng b(7u);
        EXPECT(b.restore_state(st));
        for (std::uint32_t v : future) EXPECT_EQ(b.next_u32(), v);
    }
    // A zeroed word (hand-built save) must not wedge the xorshift engine.
    goc::core::DefaultRng z(3u);
    EXPECT(z.restore_state(0));
    EXPECT(z.next_u32() != z.next_u32());
}
