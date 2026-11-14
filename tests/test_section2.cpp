// Section-2 parser parity: the C++ parser's cursor must land exactly on the
// section length (self-check) for every stock scene, matching section2_parse.py.
#include <filesystem>
#include <fstream>
#include <optional>
#include <vector>

#include "data/codec/dat_codec.h"
#include "data/section2/section2.h"
#include "stock_install.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::data::Bytes;

namespace {
std::optional<Bytes> read_file(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    if (!f) return std::nullopt;
    return Bytes((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}

// Every stock scene is 40x32 (the old box's install carried a 40x64 Scene2 and
// a 40x51 Scene10 — mods, not stock; the guard below names such a file).
struct Dim { const char* file; std::uint32_t w; std::uint32_t h; };
const Dim kDims[] = {
    {"Scene1.dat", 40, 32}, {"Scene2.dat", 40, 32}, {"Scene3.dat", 40, 32},
    {"Scene4.dat", 40, 32}, {"Scene5.dat", 40, 32}, {"Scene6.dat", 40, 32},
    {"Scene7.dat", 40, 32}, {"Scene8.dat", 40, 32}, {"Scene9.dat", 40, 32},
    {"Scene10.dat", 40, 32},
};
}  // namespace

GOC_TEST(section2_self_check_all_stock_scenes) {
    const fs::path dir = fs::path(GOC_GAME_ROOT) / "Scenarios";
    std::error_code ec;
    if (!fs::is_directory(dir, ec)) { std::printf("  [skip] no install\n"); return; }

    for (const auto& d : kDims) {
        auto raw = read_file(dir / d.file);
        if (!raw) { std::printf("  [skip] missing %s\n", d.file); continue; }
        const bool stock = goctest::scene_is_stock(d.file, *raw);
        EXPECT(stock);
        if (!stock) continue;
        Bytes decomp = goc::data::decompress(*raw);
        std::vector<goc::data::Section> secs;
        goc::data::parse_sections(decomp, secs);
        const goc::data::Section* s2 = nullptr;
        for (const auto& s : secs) if (s.id == 2) s2 = &s;
        EXPECT(s2 != nullptr);
        if (!s2) continue;
        try {
            auto info = goc::data::parse_section2(s2->data);
            EXPECT_EQ(info.width, d.w);
            EXPECT_EQ(info.height, d.h);
            const bool ok = info.self_check_ok();
            EXPECT(ok);
            if (!ok) {
                std::printf("    %s: parse_end=%zu seclen=%zu (off %lld)\n", d.file,
                            info.end, info.section_len,
                            static_cast<long long>(info.end) -
                                static_cast<long long>(info.section_len));
            }
        } catch (const std::exception& e) {
            EXPECT(false);
            std::printf("    %s: threw %s\n", d.file, e.what());
        }
    }
}
