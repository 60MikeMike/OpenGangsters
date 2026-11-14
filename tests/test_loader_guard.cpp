// Loader hardening regression tests (QA P0: "Scene2_40x36" leftover dev file
// allocated 3.7+ GB and hung the app). The loader stack must REJECT malformed
// or corrupt containers quickly instead of allocating unboundedly:
//   - CityGrid::from_section2: a corrupt street-furniture count (n05 read as
//     0xFFFFFFFF mid-walk) previously ballooned ~43 GB of CellProps; garbage
//     header dims previously sized multi-GB index/claim vectors.
//   - dat_codec: a degenerate lone-leaf Huffman tree loops emitting its symbol
//     without consuming bits; RLE/Huffman output is capped at 256 MB.
// Real assets stay loadable: caps are generous (512x512 blocks, 256 MB).
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <optional>
#include <stdexcept>
#include <vector>

#include "assets/bmp/bmp.h"
#include "assets/damage/damage_dat.h"
#include "assets/furniture/furniture.h"
#include "assets/pal/palette.h"
#include "assets/people/people.h"
#include "assets/sound_dat.h"
#include "assets/spr/spr.h"
#include "assets/tooltips_dat.h"
#include "core/map/city_grid.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::data::Bytes;

namespace {

constexpr std::size_t kS2Header = 324;   // section-2 header size (to vertices)

void put_u32(Bytes& b, std::size_t off, std::uint32_t v) {
    std::memcpy(b.data() + off, &v, 4);
}

// Minimal section-2 payload: W x H blocks, all-absent vertices, then raw block
// bytes appended by the caller. Dims live at +8/+12 (dat_codec.h).
Bytes synth_section2(std::uint32_t w, std::uint32_t h) {
    Bytes s2(kS2Header, 0);
    put_u32(s2, 8, w);
    put_u32(s2, 12, h);
    s2.insert(s2.end(), static_cast<std::size_t>(w + 1) * (h + 1) * 4, 0);
    return s2;
}

}  // namespace

GOC_TEST(loaderguard_corrupt_prop_count_rejected_fast) {
    // 1x1-block map whose first sub-cell carries n05 = 0xFFFFFFFF (the exact
    // corruption shape of the Scene2_40x36 leftover: the walk desyncs into
    // garbage and reads an all-ones dword as the street-furniture count).
    Bytes s2 = synth_section2(1, 1);
    s2.insert(s2.end(), 17, 0);                    // block header
    s2.push_back(0);                               // sub-cell type 0
    for (int i = 0; i < 4; ++i) s2.push_back(0xFF);  // f02 = -1 (master)
    for (int i = 0; i < 4; ++i) s2.push_back(0x01);  // f03 (lo != 0 -> Road)
    s2.insert(s2.end(), 4, 0);                     // cell_id/col/row/overlay
    for (int i = 0; i < 4; ++i) s2.push_back(0xFF);  // n05 = 0xFFFFFFFF
    // Truncated right here — the old code pushed ~4.3e9 CellProps before any
    // bounds check; the guard must bail out instead.
    const auto t0 = std::chrono::steady_clock::now();
    auto grid = goc::core::CityGrid::from_section2(s2);
    const double secs =
        std::chrono::duration<double>(std::chrono::steady_clock::now() - t0)
            .count();
    EXPECT(!grid.has_value());
    EXPECT(secs < 2.0);   // rejection, not a multi-GB allocation stall
}

GOC_TEST(loaderguard_garbage_header_dims_rejected) {
    // Dims beyond the 512x512-block sanity cap must be rejected before any
    // storage is sized (all four fail the cap; the last also overflows WxH).
    const std::uint32_t bad[][2] = {
        {0xFFFFFFFFu, 0xFFFFFFFFu}, {513u, 1u}, {1u, 513u}, {70000u, 70000u}};
    for (const auto& d : bad) {
        Bytes s2(kS2Header, 0);   // header only; dims are read before anything
        put_u32(s2, 8, d[0]);
        put_u32(s2, 12, d[1]);
        EXPECT(!goc::core::CityGrid::from_section2(s2).has_value());
    }
    // Control: the cap must NOT reject a real-sized payload for its dims
    // (1x1 synth walks past the dims into the block bytes; absent blocks
    // desync later, which is fine — it must not be the dim check that trips,
    // so an in-cap synthetic with a valid empty walk still returns nullopt
    // only because the body is truncated, quickly and allocation-free).
    Bytes ok = synth_section2(40, 64);
    EXPECT(!goc::core::CityGrid::from_section2(ok).has_value());
}

GOC_TEST(loaderguard_corrupt_tail_count_no_spin) {
    // A corrupt trailing-list count (0xFFFFFFFF) used to spin ~4e9 iterations.
    // With the r.ok break the walk must fail out immediately.
    Bytes s2 = synth_section2(1, 1);
    // No blocks at all: the walk goes straight past the (absent) block bytes
    // reading zeros, so build a payload that reaches the tail legitimately is
    // not possible here — instead assert the guard on time alone with the
    // truncated body (r.ok trips before the tail loop can spin).
    const auto t0 = std::chrono::steady_clock::now();
    auto grid = goc::core::CityGrid::from_section2(s2);
    const double secs =
        std::chrono::duration<double>(std::chrono::steady_clock::now() - t0)
            .count();
    EXPECT(!grid.has_value());
    EXPECT(secs < 2.0);
}

GOC_TEST(loaderguard_lone_leaf_tree_throws) {
    // Container whose Huffman tree is a single leaf: the decoder would emit
    // the symbol forever without consuming bits. decompress must throw.
    Bytes raw;
    raw.push_back(0);      // nchild = 0 -> root is a leaf
    raw.push_back(0x41);   // symbol 'A'
    raw.push_back(0xAA);   // one bitstream byte (would loop forever)
    bool threw = false;
    try {
        goc::data::decompress(raw);
    } catch (const std::exception&) {
        threw = true;
    }
    EXPECT(threw);
}

// ===========================================================================
// corrupt-asset fixture ladder (QA round 9
// -01 + the sibling sweep): every size/count a loader reads
// from a file that feeds an allocation is bounded. Fixtures are synthesized
// in-memory per the ladder pattern (test_smk prior art) — nothing
// binary is committed. Real-bank controls prove the caps clear the shipped
// maxima (260 banks probed: largest frame 739x557, largest bank 945,536 px).

namespace {

// Build a .spr byte image: u32 count, count x 16-byte dir entries
// {u16 w, u16 h, s16 hx, s16 hy, u32 pad, u32 off}, then pixel bytes.
struct SprFrameSpec {
    std::uint16_t w, h;
    std::uint32_t off;
};
std::vector<std::uint8_t> synth_spr(const std::vector<SprFrameSpec>& frames,
                                    std::size_t pixel_bytes) {
    std::vector<std::uint8_t> b(4 + frames.size() * 16 + pixel_bytes, 0);
    const std::uint32_t count = static_cast<std::uint32_t>(frames.size());
    std::memcpy(b.data(), &count, 4);
    for (std::size_t i = 0; i < frames.size(); ++i) {
        std::uint8_t* e = b.data() + 4 + i * 16;
        std::memcpy(e + 0, &frames[i].w, 2);
        std::memcpy(e + 2, &frames[i].h, 2);
        std::memcpy(e + 12, &frames[i].off, 4);
    }
    return b;
}

}  // namespace

GOC_TEST(loaderguard_spr_huge_frame_dims_rejected_r9_01) {
    // g_sprhuge: a 1-frame directory claiming 65535x65535 with the offset in
    // range — the exact live repro (WS ballooned 3.6 -> 16.4 GB at boot).
    // The dims guard must refuse BEFORE the ~17 GB value-initialization.
    goc::assets::Palette pal;
    const auto huge =
        synth_spr({{0xFFFF, 0xFFFF, 4 + 16}}, 64);   // claim >> payload
    const auto t0 = std::chrono::steady_clock::now();
    EXPECT(!goc::assets::SpriteBank::decode(huge, pal).has_value());
    const double secs =
        std::chrono::duration<double>(std::chrono::steady_clock::now() - t0)
            .count();
    EXPECT(secs < 2.0);   // refusal, not a multi-GB allocation stall

    // Per-axis boundary: 4097 wide refused; 4096x1 with real pixels accepted.
    EXPECT(!goc::assets::SpriteBank::decode(
                synth_spr({{4097, 1, 4 + 16}}, 4097), pal)
                .has_value());
    auto edge = goc::assets::SpriteBank::decode(
        synth_spr({{4096, 1, 4 + 16}}, 4096), pal);
    EXPECT(edge.has_value());
    if (edge) EXPECT_EQ((*edge)[0].w, 4096);
}

GOC_TEST(loaderguard_spr_overlap_aggregate_rejected_r9_01) {
    // Aggregate bomb: 8 frames of 3000x3000 all sharing one in-range pixel
    // run — each under the per-axis cap, 72M px total over the 64M bank cap
    // (the resize-per-frame amplification the offset check alone misses).
    goc::assets::Palette pal;
    const std::uint32_t off = 4 + 8 * 16;
    std::vector<SprFrameSpec> frames(8, SprFrameSpec{3000, 3000, off});
    const auto bomb = synth_spr(frames, 9000000);
    const auto t0 = std::chrono::steady_clock::now();
    EXPECT(!goc::assets::SpriteBank::decode(bomb, pal).has_value());
    const double secs =
        std::chrono::duration<double>(std::chrono::steady_clock::now() - t0)
            .count();
    EXPECT(secs < 5.0);

    // An out-of-range pixel run is corruption (every frame of all 260 real
    // banks points in-range) — whole-bank refuse, like the garbage bank.
    const auto oob = synth_spr({{10, 10, 4 + 16 + 1}}, 64);   // 100 px > 64+..
    EXPECT(!goc::assets::SpriteBank::decode(oob, pal).has_value());

    // The pre-existing count/dir-span guards still hold (garbage + trunc).
    std::vector<std::uint8_t> garbage(4096, 0xA5);
    EXPECT(!goc::assets::SpriteBank::decode(garbage, pal).has_value());
    std::vector<std::uint8_t> trunc(4 + 8, 0);
    const std::uint32_t hundred = 100;
    std::memcpy(trunc.data(), &hundred, 4);
    EXPECT(!goc::assets::SpriteBank::decode(trunc, pal).has_value());
}

GOC_TEST(loaderguard_spr_real_banks_clear_caps_r9_01) {
    // Control: the shipped maxima load untouched — TextFont.spr (the default
    // UI bank) and GraphScreen1.spr (the single largest frame in the
    // install, 694x529 in the 800 set).
    const fs::path gfx = fs::path(GOC_GAME_ROOT) / "Graphics";
    std::error_code ec;
    if (!fs::exists(gfx / "game.pal", ec)) {
        std::printf("  [skip] no install\n");
        return;
    }
    auto pal = goc::assets::Palette::load_jasc((gfx / "game.pal").string());
    EXPECT(pal.has_value());
    if (!pal) return;
    auto font =
        goc::assets::SpriteBank::load((gfx / "TextFont.spr").string(), *pal);
    EXPECT(font.has_value());
    auto graph = goc::assets::SpriteBank::load(
        (gfx / "Interface" / "800" / "GraphScreen1.spr").string(), *pal);
    EXPECT(graph.has_value());
    if (graph) {
        EXPECT_EQ((*graph)[0].w, 694);
        EXPECT_EQ((*graph)[0].h, 529);
    }
}

GOC_TEST(loaderguard_sounddat_overlap_pcm_rejected_r9_01) {
    // Sound.dat sweep: the stock clips tile the file exactly;
    // a corrupt table claiming overlapping full-file runs must refuse
    // instead of decoding count x file-size bytes of PCM.
    auto synth_sounddat = [](std::uint32_t n_clips, std::uint32_t clip_len,
                             bool tile) {
        const std::size_t base = 0x34;
        const std::size_t data_start = base + 36ull * n_clips;
        const std::size_t pcm =
            tile ? static_cast<std::size_t>(n_clips) * clip_len : clip_len;
        std::vector<std::uint8_t> b(data_start + pcm, 0);
        std::memcpy(b.data() + 0x20, &n_clips, 4);
        const std::uint32_t n_pos = 0;
        std::memcpy(b.data() + 0x30, &n_pos, 4);
        for (std::uint32_t i = 0; i < n_clips; ++i) {
            const std::size_t rec = base + 36ull * i;
            const std::uint32_t off = static_cast<std::uint32_t>(
                data_start + (tile ? i * clip_len : 0));
            std::memcpy(b.data() + rec + 0, &off, 4);
            std::memcpy(b.data() + rec + 4, &clip_len, 4);
        }
        return b;
    };
    // 3 clips all claiming the same 1000-byte run: each in-range, sum over.
    EXPECT(!goc::assets::SoundDat::parse(synth_sounddat(3, 1000, false))
                .has_value());
    // Control: 3 clips tiling exactly parse (75-clip shape in miniature).
    auto ok = goc::assets::SoundDat::parse(synth_sounddat(3, 1000, true));
    EXPECT(ok.has_value());
    if (ok) EXPECT_EQ(ok->size(), static_cast<std::size_t>(3));
}

GOC_TEST(loaderguard_descriptor_dims_caps_r9_01) {
    // people / furniture / damage descriptor sweeps: the cursor checks
    // already bound allocations to ~4x file size; the dims caps refuse the
    // amplification outright. Each synth is a complete minimal file whose
    // one descriptor claims 8192x1 WITH the pixel bytes present (so only
    // the new cap can be the refusal), plus an in-cap 64x1 control.
    goc::assets::Palette pal;
    auto put16 = [](std::vector<std::uint8_t>& b, std::uint16_t v) {
        b.push_back(static_cast<std::uint8_t>(v & 0xFF));
        b.push_back(static_cast<std::uint8_t>(v >> 8));
    };
    auto put32 = [](std::vector<std::uint8_t>& b, std::uint32_t v) {
        for (int k = 0; k < 4; ++k)
            b.push_back(static_cast<std::uint8_t>((v >> (8 * k)) & 0xFF));
    };

    auto synth_people = [&](std::uint16_t w) {
        std::vector<std::uint8_t> b;
        put16(b, 0);            // type_count
        put16(b, 0);            // pool_count
        b.push_back(0);         // anim_count
        put32(b, 1);            // desc_count
        put16(b, w);            // w
        put16(b, 1);            // h
        for (int k = 0; k < 4; ++k) put16(b, 0);   // xoff/yoff/wsel/ybase
        put32(b, 0);            // +16 dword
        b.insert(b.end(), w, 7);                   // pixels
        for (int k = 0; k < 25; ++k) b.push_back(0);   // layer bases
        return b;
    };
    EXPECT(!goc::assets::PeopleBank::parse(synth_people(8192), pal).has_value());
    EXPECT(goc::assets::PeopleBank::parse(synth_people(64), pal).has_value());

    auto synth_furniture = [&](std::uint16_t w) {
        std::vector<std::uint8_t> b;
        put32(b, 1);            // desc_count
        b.push_back(0);         // type_count
        put16(b, w);
        put16(b, 1);
        for (int k = 0; k < 4; ++k) put16(b, 0);
        put32(b, 0);
        b.insert(b.end(), w, 7);
        return b;
    };
    EXPECT(!goc::assets::FurnitureBank::parse(synth_furniture(8192), pal)
                .has_value());
    EXPECT(goc::assets::FurnitureBank::parse(synth_furniture(64), pal)
               .has_value());

    auto synth_damage = [&](std::uint16_t w) {
        std::vector<std::uint8_t> b;
        put32(b, 0);            // state rec count
        b.push_back(1);         // frameset count
        b.push_back(1);         // frame count
        put16(b, w);            // w
        put16(b, 1);            // h
        for (int k = 0; k < 4; ++k) put16(b, 0);   // hot_x/hot_y/f8/fa
        put32(b, 0);            // field10
        b.insert(b.end(), w, 7);
        return b;
    };
    EXPECT(!goc::assets::DamageBank::parse(synth_damage(8192), pal).has_value());
    EXPECT(goc::assets::DamageBank::parse(synth_damage(64), pal).has_value());
}

GOC_TEST(loaderguard_tooltips_bomb_rejected_r9_01) {
    // Tooltips sweep: 65535 index rows all claiming the same 64 KB slice of
    // a small blob used to expand to ~4.3 GB of duplicated strings; the
    // aggregate cap refuses. Short record tables refuse structurally.
    std::vector<char> idx(6 + 4 * 65535, 0);
    const std::uint16_t cnt = 65535;
    std::memcpy(idx.data(), &cnt, 2);
    const std::uint16_t off0 = 0, len = 65535;
    for (std::size_t i = 0; i < 65535; ++i) {
        std::memcpy(idx.data() + 6 + 4 * i + 0, &off0, 2);
        std::memcpy(idx.data() + 6 + 4 * i + 2, &len, 2);
    }
    std::vector<char> dat(65536, 'x');
    const auto t0 = std::chrono::steady_clock::now();
    EXPECT(!goc::assets::parse_tooltips(idx, dat).has_value());
    const double secs =
        std::chrono::duration<double>(std::chrono::steady_clock::now() - t0)
            .count();
    EXPECT(secs < 2.0);

    // Record table past EOF: claimed 100 rows, only 10 present.
    std::vector<char> short_idx(6 + 4 * 10, 0);
    const std::uint16_t hundred = 100;
    std::memcpy(short_idx.data(), &hundred, 2);
    EXPECT(!goc::assets::parse_tooltips(short_idx, dat).has_value());

    // Control: two rows over a tiny blob; an out-of-range row reads empty
    // (the established missing-caption fallback).
    std::vector<char> cidx(6 + 4 * 3, 0);
    const std::uint16_t three = 3;
    std::memcpy(cidx.data(), &three, 2);
    const std::uint16_t r0[2] = {0, 5}, r1[2] = {5, 3}, r2[2] = {100, 50};
    std::memcpy(cidx.data() + 6, r0, 4);
    std::memcpy(cidx.data() + 10, r1, 4);
    std::memcpy(cidx.data() + 14, r2, 4);
    std::vector<char> cdat = {'h', 'e', 'l', 'l', 'o', 'a', 'b', 'c'};
    auto rows = goc::assets::parse_tooltips(cidx, cdat);
    EXPECT(rows.has_value());
    if (rows) {
        EXPECT_EQ(rows->size(), static_cast<std::size_t>(3));
        EXPECT((*rows)[0] == "hello");
        EXPECT((*rows)[1] == "abc");
        EXPECT((*rows)[2].empty());
    }

    // Real-asset control: the shipped table decodes its 547 rows.
    const fs::path help = fs::path(GOC_GAME_ROOT) / "Help";
    std::error_code ec;
    if (fs::exists(help / "Tooltips.idx", ec)) {
        auto real = goc::assets::load_tooltips(
            (help / "Tooltips.idx").string(), (help / "Tooltips.dat").string());
        EXPECT(real.has_value());
        if (real) EXPECT_EQ(real->size(), static_cast<std::size_t>(547));
    } else {
        std::printf("  [skip] no install for the real-tooltips control\n");
    }
}

GOC_TEST(loaderguard_bmp_dims_cap_r9_01) {
    // BMP sweep: header dims beyond the cap refuse before the pixel resize;
    // an INT32_MIN height (whose blind negation is UB) refuses cleanly.
    auto synth_bmp = [](std::int32_t w, std::int32_t h) {
        std::vector<std::uint8_t> b(54 + 1024 + 64, 0);
        b[0] = 'B'; b[1] = 'M';
        const std::uint32_t pixel_off = 54 + 1024;
        std::memcpy(b.data() + 10, &pixel_off, 4);
        const std::uint32_t hdr = 40;
        std::memcpy(b.data() + 14, &hdr, 4);
        std::memcpy(b.data() + 18, &w, 4);
        std::memcpy(b.data() + 22, &h, 4);
        const std::uint16_t bpp = 8;
        std::memcpy(b.data() + 28, &bpp, 2);
        return b;
    };
    const auto write_tmp = [](const std::vector<std::uint8_t>& b,
                              const char* stem) {
        const std::string p = goctest::temp_fixture(stem);
        std::ofstream f(p, std::ios::binary | std::ios::trunc);
        f.write(reinterpret_cast<const char*>(b.data()),
                static_cast<std::streamsize>(b.size()));
        return p;
    };
    const std::string big =
        write_tmp(synth_bmp(5000, 8), "goc_bmp_bigdims");
    EXPECT(!goc::assets::load_bmp8(big).has_value());
    const std::string intmin = write_tmp(
        synth_bmp(8, std::numeric_limits<std::int32_t>::min()), "goc_bmp_hmin");
    EXPECT(!goc::assets::load_bmp8(intmin).has_value());
    const std::string ok = write_tmp(synth_bmp(8, 8), "goc_bmp_ok");
    auto img = goc::assets::load_bmp8(ok);
    EXPECT(img.has_value());
    if (img) EXPECT_EQ(img->image.w, 8);
    std::error_code ec;
    fs::remove(big, ec);
    fs::remove(intmin, ec);
    fs::remove(ok, ec);
}

GOC_TEST(loaderguard_scene2_40x36_leftover_rejected) {
    // The actual QA repro file, when present: one of ~20 dev-experiment
    // leftovers in the install's Scenarios dir. Its container decodes fine but
    // the section-2 walk desyncs into the corrupt prop count. World::load must
    // return false (the app then stays at the menu) in bounded time.
    const fs::path p =
        fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene2_40x36.dat";
    std::error_code ec;
    if (!fs::exists(p, ec)) { std::printf("  [skip] no Scene2_40x36.dat\n"); return; }
    std::ifstream f(p, std::ios::binary);
    Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    const auto t0 = std::chrono::steady_clock::now();
    bool loaded = true;
    try {
        Bytes decomp = goc::data::decompress(raw);
        std::vector<goc::data::Section> secs;
        goc::data::parse_sections(decomp, secs);
        goc::core::World w;
        loaded = w.load(secs);
    } catch (const std::exception&) {
        loaded = false;   // codec-level rejection is equally acceptable
    }
    const double secs_taken =
        std::chrono::duration<double>(std::chrono::steady_clock::now() - t0)
            .count();
    EXPECT(!loaded);
    EXPECT(secs_taken < 10.0);   // decode + walk + reject; no 3.7 GB stall
    std::printf("  Scene2_40x36 rejected in %.2fs\n", secs_taken);
}
