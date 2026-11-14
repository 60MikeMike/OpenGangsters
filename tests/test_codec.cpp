// Codec tests: the C++ .dat decompressor must byte-match the Python oracle
// on every stock scene, and recompress must
// round-trip. Golden SHA-256 values were produced by the oracle.
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <vector>

#include "data/codec/dat_codec.h"
#include "sha256.h"
#include "stock_install.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::data::Bytes;

namespace {

struct Golden {
    const char* file;
    const char* sha256;   // SHA-256 of the DECOMPRESSED bytes (from Python oracle)
    std::uint32_t width;
    std::uint32_t height;
};

// From section2_parse.py over the STOCK GOG
// install (all ten re-derived 2026-11-02; Scene2/Scene10 had been pinned to
// the old box's modified copies).
const Golden kGolden[] = {
    {"Scene1.dat",  "83128390903c47154423e02ae388cdf1ebbd3c714c8770d8b74bac6a1ac20d65", 40, 32},
    {"Scene2.dat",  "af0ade34f8a85aa0291c1d5b206365036fc29ea686ef54a8d784d59ec519b065", 40, 32},
    {"Scene3.dat",  "2f356a3b6091459b342c7a6ab7c1fdcec163b36f45136f38ca49be55863f5465", 40, 32},
    {"Scene4.dat",  "354c02c2518053108cb5ff7fe417e89a05cd3fee6b9e13984815bcc0aadb7252", 40, 32},
    {"Scene5.dat",  "30237cc9aa5f2cc5c61dbd58fb0a6293f69bd244e0f6d9096434a285ed645c3d", 40, 32},
    {"Scene6.dat",  "4c65c969b85ac471c348b37ca4bb15fba1bf2d8cf67f75d8f73e64182469b437", 40, 32},
    {"Scene7.dat",  "610d5196392c0c001f228f3e367c658fc2fd7394d5f0ea830627a3d23d7fa7ed", 40, 32},
    {"Scene8.dat",  "d849f110ff3de9cd232543d5f71134bff7036c8f4231e801396eb29366143758", 40, 32},
    {"Scene9.dat",  "23db16af8bb45d53edf680017ab0ee4181a722e69c234aada5dbb2fb74f7a5cb", 40, 32},
    {"Scene10.dat", "9ee0b9e2ff712677c048c6d4fb88a96a29fec0762e4d82b59269f4ea4f416ac0", 40, 32},
};

std::optional<Bytes> read_file(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    if (!f) return std::nullopt;
    return Bytes((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}

fs::path scenarios_dir() {
    return fs::path(GOC_GAME_ROOT) / "Scenarios";
}

}  // namespace

GOC_TEST(codec_decompress_matches_python_oracle) {
    const fs::path dir = scenarios_dir();
    std::error_code ec;
    if (!fs::is_directory(dir, ec)) {
        std::printf("  [skip] game install not found at %s\n", dir.string().c_str());
        return;
    }
    for (const auto& g : kGolden) {
        auto raw = read_file(dir / g.file);
        if (!raw) { std::printf("  [skip] missing %s\n", g.file); continue; }
        const bool stock = goctest::scene_is_stock(g.file, *raw);
        EXPECT(stock);
        if (!stock) continue;
        Bytes decomp = goc::data::decompress(*raw);
        const std::string got = goctest::sha256_hex(decomp);
        const bool ok = (got == g.sha256);
        EXPECT(ok);
        if (!ok) {
            std::printf("    %s: sha mismatch\n      got %s\n      exp %s\n",
                        g.file, got.c_str(), g.sha256);
        }
    }
}

GOC_TEST(codec_recompress_round_trips) {
    const fs::path dir = scenarios_dir();
    std::error_code ec;
    if (!fs::is_directory(dir, ec)) { std::printf("  [skip] no install\n"); return; }
    // Scene1 is enough to exercise recompress(); it is the M1a in-game-proven file.
    auto raw = read_file(dir / "Scene1.dat");
    if (!raw) { std::printf("  [skip] no Scene1.dat\n"); return; }
    Bytes decomp = goc::data::decompress(*raw);
    Bytes recomp = goc::data::recompress(decomp, *raw);
    Bytes decomp2 = goc::data::decompress(recomp);
    EXPECT(decomp == decomp2);
    // recompress reuses the original tree verbatim -> tree bytes identical.
    EXPECT(recomp.size() >= 1532);
}

GOC_TEST(codec_rle_round_trip_unit) {
    Bytes in = {1, 1, 1, 1, 2, 3, 4, 4, 5, 6, 6, 6, 6, 6, 7};
    Bytes enc = goc::data::rle_encode(in);
    Bytes dec = goc::data::rle_decode(enc);
    EXPECT(dec == in);
}

GOC_TEST(codec_parse_sections_scene1) {
    const fs::path dir = scenarios_dir();
    std::error_code ec;
    if (!fs::is_directory(dir, ec)) { std::printf("  [skip] no install\n"); return; }
    auto raw = read_file(dir / "Scene1.dat");
    if (!raw) { std::printf("  [skip] no Scene1.dat\n"); return; }
    Bytes decomp = goc::data::decompress(*raw);
    std::vector<goc::data::Section> secs;
    std::uint32_t count = goc::data::parse_sections(decomp, secs);
    EXPECT_EQ(count, 25u);
    bool has_s2 = false;
    for (const auto& s : secs) if (s.id == 2) has_s2 = true;
    EXPECT(has_s2);
}
