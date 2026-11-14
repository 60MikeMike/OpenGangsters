// (sweep 2026-11-11, file E2): file parsers and the platform layer hold up against
// a damaged or hostile input. Every case here builds its own bytes or files; none needs
// the install, and none changes what a well-formed game loads or plays. One section per
// finding, E2-1 to E2-9 (E2-5 is the).
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "data/codec/dat_codec.h"
#include "data/scenario/retail_save.h"
#include "data/scenario/section15.h"
#include "platform/audio/audio.h"
#include "platform/sdl/sdl_platform.h"
#include "platform/vfs/vfs.h"
#include "test_framework.h"
#include "util/png.h"

#if GOC_HAVE_SDL3
#include <SDL3/SDL.h>
#endif

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <psapi.h>
#endif

namespace fs = std::filesystem;
using goc::data::Bytes;

// ---------------------------------------------------------------------------
// E2-1: build_node kept a node with a single child; the decoder then stepped to the
// missing side, nodes[size_t(-1)]. Retail's reader 0x6CA7F0 takes any child count too
// and its decoder would follow the null pointer; the recode refuses the tree.
GOC_TEST(rev4_e2_1_huffman_node_with_one_child_is_refused) {
    // root {1 child: 'L' -> leaf 'A'}, root symbol, one stream byte whose first bit
    // goes right.
    const Bytes one_child = {1, 0x4C, 0, 0x41, 0, 0x80};
    bool threw = false;
    try {
        (void)goc::data::decompress(one_child);
    } catch (const std::exception&) {
        threw = true;
    }
    EXPECT(threw);

    // Two children, both marked 'L': the right side is still missing.
    const Bytes same_side = {2, 0x4C, 0, 0x41, 0x4C, 0, 0x42, 0, 0x80};
    threw = false;
    try {
        (void)goc::data::decompress(same_side);
    } catch (const std::exception&) {
        threw = true;
    }
    EXPECT(threw);

    // Control: a two-leaf tree still decodes. Left = 0x01 (an RLE "one literal"),
    // right = 'A'; the byte 0b01000000 reads 01 41 01 01 01 01 01 01 -> 'A' 1 1 1.
    const Bytes two_leaves = {2, 0x4C, 0, 0x01, 0x52, 0, 0x41, 0, 0x40};
    Bytes out;
    threw = false;
    try {
        out = goc::data::decompress(two_leaves);
    } catch (const std::exception&) {
        threw = true;
    }
    EXPECT(!threw);
    EXPECT_EQ(out.size(), 4u);
    if (out.size() == 4) {
        EXPECT_EQ(out[0], 0x41);
        EXPECT_EQ(out[3], 1);
    }
}

// ---------------------------------------------------------------------------
// E2-2: rd_goal (type 6) -> rd_goalstack -> rd_goal had no depth limit, so a few
// megabytes of "01 00 06 ........" ran the stack out (the load menu walks section 15 of
// every save it lists). rd_orgtree and rd_prop_chain already stop at 64.
namespace {

void put_u16(Bytes& b, std::uint16_t v) {
    b.push_back(static_cast<std::uint8_t>(v & 0xFF));
    b.push_back(static_cast<std::uint8_t>(v >> 8));
}
void put_u32(Bytes& b, std::uint32_t v) {
    for (int i = 0; i < 4; ++i)
        b.push_back(static_cast<std::uint8_t>((v >> (8 * i)) & 0xFF));
}
void put_zeros(Bytes& b, std::size_t n) { b.insert(b.end(), n, 0); }

// One top-level section-15 record of tag 16 (an ACTOR walk) whose order carries a goal
// stack nested `depth` deep: each level is {u16 count = 1; u8 goal type 6; 8 bytes}.
// `closed` appends the innermost empty stack, every goal's trailing byte, the rest of
// the actor and the empty NameSet list, so the walk lands on the payload end.
Bytes nested_goal_payload(std::size_t depth, bool closed) {
    Bytes p;
    put_u32(p, 1);          // one record
    p.push_back(16);        // tag 16
    put_zeros(p, 48);       // M base
    put_zeros(p, 2);        // +88 / +89
    put_u32(p, 1);          // an order follows
    put_zeros(p, 54);       // OTGT, scenario dialect, both blobs empty
    for (std::size_t i = 0; i < depth; ++i) {
        put_u16(p, 1);
        p.push_back(6);
        put_zeros(p, 8);
    }
    if (closed) {
        put_u16(p, 0);            // the innermost stack is empty
        put_zeros(p, depth);      // each goal's last byte
        put_zeros(p, 6 + 12);     // actor tail
        put_u32(p, 0);            // NameSet list
    }
    return p;
}

}  // namespace

GOC_TEST(rev4_e2_2_section15_goal_stack_depth_is_bounded) {
    // Control: eight levels, closed properly, parse to one record.
    {
        const goc::data::Section15 s =
            goc::data::parse_section15(nested_goal_payload(8, true));
        EXPECT(s.ok);
        EXPECT_EQ(s.records.size(), 1u);
    }
    // 64 nested stacks are the last depth taken; 65 is refused.
    EXPECT(goc::data::parse_section15(nested_goal_payload(64, true)).ok);
    EXPECT(!goc::data::parse_section15(nested_goal_payload(65, true)).ok);
    // 200,000 levels (2.2 MB): refused, not a stack overflow.
    const goc::data::Section15 deep =
        goc::data::parse_section15(nested_goal_payload(200000, false));
    EXPECT(!deep.ok);
    EXPECT(deep.records.empty());
}

// ---------------------------------------------------------------------------
// E2-3: `4 + len <= size` was evaluated in 32 bits, so len >= 0xFFFFFFFC wrapped to a
// small number, passed, and the NUL scan ran `len` bytes past the section.
GOC_TEST(rev4_e2_3_retail_save_version_length_cannot_wrap) {
    std::vector<goc::data::Section> secs(2);
    secs[0].id = 2;
    secs[0].data.assign(96, 0);
    secs[1].id = 24;
    // 4 length bytes + 8 text bytes, with 64 more non-zero bytes kept behind the
    // vector's end (capacity, not size) so the old scan read owned memory.
    secs[1].data.assign(4 + 8 + 64, 0x41);
    const std::uint32_t len = 0xFFFFFFFCu;
    std::memcpy(secs[1].data.data(), &len, 4);
    secs[1].data.resize(4 + 8);
    const goc::data::RetailSaveInfo wrapped = goc::data::peek_retail_save(secs);
    EXPECT(wrapped.version.empty());
    EXPECT(!wrapped.retail_build);

    // One past the section is refused as well; an exact fit is read.
    const std::uint32_t over = 9;
    std::memcpy(secs[1].data.data(), &over, 4);
    EXPECT(goc::data::peek_retail_save(secs).version.empty());
    const std::uint32_t fit = 8;
    std::memcpy(secs[1].data.data(), &fit, 4);
    EXPECT_EQ(goc::data::peek_retail_save(secs).version, std::string(8, 'A'));
}

// ---------------------------------------------------------------------------
// E2-4: load_wav_sound copied nChannels and the sample rate out of the fmt chunk
// unchecked. play_panned divides by the channel count; loop_fill's slice is rate * 3 /
// 20 frames, 0 below 7 Hz, and its refill loop then never ends. Every sample the game
// ships is PCM mono 22050 Hz 16-bit (220 of 220 files).
namespace {

Bytes wav_bytes(std::uint16_t channels, std::uint32_t freq, std::uint16_t bits,
                std::size_t data_bytes) {
    Bytes b;
    const auto tag = [&](const char* t) { b.insert(b.end(), t, t + 4); };
    tag("RIFF");
    put_u32(b, static_cast<std::uint32_t>(36 + data_bytes));
    tag("WAVE");
    tag("fmt ");
    put_u32(b, 16);
    put_u16(b, 1);          // PCM
    put_u16(b, channels);
    put_u32(b, freq);
    put_u32(b, freq * channels * (bits / 8u));
    put_u16(b, static_cast<std::uint16_t>(channels * (bits / 8u)));
    put_u16(b, bits);
    tag("data");
    put_u32(b, static_cast<std::uint32_t>(data_bytes));
    for (std::size_t i = 0; i < data_bytes; ++i)
        b.push_back(static_cast<std::uint8_t>(i * 7));
    return b;
}

std::string write_temp(const fs::path& dir, const char* name, const Bytes& bytes) {
    std::error_code ec;
    fs::create_directories(dir, ec);
    const fs::path p = dir / name;
    std::ofstream f(p, std::ios::binary);
    f.write(reinterpret_cast<const char*>(bytes.data()),
            static_cast<std::streamsize>(bytes.size()));
    return p.string();
}

}  // namespace

GOC_TEST(rev4_e2_4_wav_with_no_channels_or_a_few_hz_is_refused) {
    const fs::path dir = goctest::temp_fixture_dir("goc_rev4_wav");
    const auto load = [&](const char* name, std::uint16_t ch, std::uint32_t hz,
                          std::uint16_t bits) {
        return goc::platform::load_wav_sound(
            write_temp(dir, name, wav_bytes(ch, hz, bits, 64)));
    };
    EXPECT(!load("ch0.wav", 0, 22050, 16).valid());
    EXPECT(!load("ch0_8bit.wav", 0, 22050, 8).valid());
    EXPECT(!load("ch3.wav", 3, 22050, 16).valid());
    EXPECT(!load("hz0.wav", 1, 0, 16).valid());
    EXPECT(!load("hz5.wav", 1, 5, 16).valid());
    EXPECT(!load("hz5_8bit.wav", 1, 5, 8).valid());
    EXPECT(!load("hz_huge.wav", 1, 0x80000000u, 16).valid());

    // Controls: the shipped shape, stereo, and an 8-bit sample still load.
    const goc::platform::SoundBuffer mono = load("mono.wav", 1, 22050, 16);
    EXPECT(mono.valid());
    EXPECT_EQ(mono.channels, 1);
    EXPECT_EQ(mono.freq, 22050);
    EXPECT_EQ(mono.pcm.size(), 64u);
    const goc::platform::SoundBuffer stereo = load("stereo.wav", 2, 44100, 16);
    EXPECT(stereo.valid());
    EXPECT_EQ(stereo.channels, 2);
    const goc::platform::SoundBuffer eight = load("eight.wav", 1, 11025, 8);
    EXPECT(eight.valid());
    EXPECT_EQ(eight.pcm.size(), 128u);

    std::error_code ec;
    fs::remove_all(dir, ec);
}

// ---------------------------------------------------------------------------
// E2-6: present_frame destroyed its streaming texture before creating the next one and
// returned on a failed create with the destroyed pointer still stored, so the next
// frame of the old size drew through it and ~Window destroyed it again. Runs on SDL's
// dummy video driver with the software renderer (no display needed); the headless
// build has no window to test. The refused size prints one SDL_CreateTexture line on
// stderr.
#if GOC_HAVE_SDL3
GOC_TEST(rev4_e2_6_present_frame_recovers_after_a_failed_texture) {
    if (SDL_WasInit(SDL_INIT_VIDEO) != 0) {
        std::printf("  [skip] SDL video is already up in this process\n");
        return;
    }
    SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "dummy");
    SDL_SetHint(SDL_HINT_RENDER_DRIVER, "software");
    {
        goc::platform::WindowConfig cfg;
        cfg.width = 64;
        cfg.height = 48;
        cfg.resizable = false;
        goc::platform::Window w(cfg);
        const char* drv = w.valid() ? SDL_GetCurrentVideoDriver() : nullptr;
        if (!w.valid() || !drv || std::strcmp(drv, "dummy") != 0) {
            std::printf("  [skip] no dummy video driver in this SDL build\n");
        } else {
            const auto frame = [](std::uint8_t r, std::uint8_t g, std::uint8_t b) {
                std::vector<std::uint8_t> px(64u * 48u * 4u);
                for (std::size_t i = 0; i < px.size(); i += 4) {
                    px[i] = r;
                    px[i + 1] = g;
                    px[i + 2] = b;
                    px[i + 3] = 255;
                }
                return px;
            };
            const auto centre = [](std::uint8_t& r, std::uint8_t& g, std::uint8_t& b) {
                int n = 0;
                SDL_Window** wins = SDL_GetWindows(&n);
                SDL_Renderer* ren = (wins && n > 0) ? SDL_GetRenderer(wins[0]) : nullptr;
                SDL_free(wins);
                SDL_Surface* s = ren ? SDL_RenderReadPixels(ren, nullptr) : nullptr;
                if (!s) return false;
                std::uint8_t a = 0;
                const bool ok = SDL_ReadSurfacePixel(s, s->w / 2, s->h / 2, &r, &g, &b, &a);
                SDL_DestroySurface(s);
                return ok;
            };
            std::uint8_t r = 0, g = 0, b = 0;
            const std::vector<std::uint8_t> red = frame(255, 0, 0);
            w.present_frame(64, 48, red.data());
            EXPECT(centre(r, g, b));
            EXPECT_EQ(r, 255);
            EXPECT_EQ(g, 0);
            // A size no renderer takes: the old texture is gone, the new one fails.
            w.present_frame(0, 48, red.data());
            // The next frame of the first size has to reach the window.
            const std::vector<std::uint8_t> green = frame(0, 255, 0);
            w.present_frame(64, 48, green.data());
            r = g = b = 0;
            EXPECT(centre(r, g, b));
            EXPECT_EQ(r, 0);
            EXPECT_EQ(g, 255);
            EXPECT_EQ(b, 0);
        }
    }
    SDL_ResetHint(SDL_HINT_VIDEO_DRIVER);
    SDL_ResetHint(SDL_HINT_RENDER_DRIVER);
}
#endif

// ---------------------------------------------------------------------------
// E2-7: every PNG written (F12, every dump) reserved the 1 GiB IDAT chunk cap up front.
// A 16 x 16 image is 1 KB of stream.
namespace {

// The process's committed bytes now and at their highest (Windows only). A test that
// wants to show "this call asked for hundreds of megabytes" reads both around the call:
// the peak may not pass the larger of its old value and `now + slack`. When an earlier
// test in the same run already pushed the peak that high the check cannot see the call
// (it passes); run the test alone with --filter to see it fail on the old code.
bool commit_bytes(std::size_t& now, std::size_t& peak) {
#if defined(_WIN32)
    PROCESS_MEMORY_COUNTERS_EX pmc{};
    if (!GetProcessMemoryInfo(GetCurrentProcess(),
                              reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&pmc),
                              sizeof(pmc)))
        return false;
    now = pmc.PrivateUsage;
    peak = pmc.PeakPagefileUsage;
    return true;
#else
    (void)now;
    (void)peak;
    return false;
#endif
}
constexpr std::size_t kSlack = 192u * 1024u * 1024u;

struct CommitProbe {
    std::size_t now0 = 0, peak0 = 0;
    bool live = false;
    CommitProbe() { live = commit_bytes(now0, peak0); }
    // True when the call between construction and here stayed inside the slack.
    bool stayed_small() const {
        std::size_t now1 = 0, peak1 = 0;
        if (!live || !commit_bytes(now1, peak1)) return true;
        return peak1 <= std::max(peak0, now0 + kSlack);
    }
};

}  // namespace

GOC_TEST(rev4_e2_7_png_writer_buffer_follows_the_image) {
    const fs::path dir = goctest::temp_fixture_dir("goc_rev4_png");
    std::error_code ec;
    fs::create_directories(dir, ec);
    const std::string path = (dir / "small.png").string();
    std::vector<std::uint8_t> rgba(16u * 16u * 4u);
    for (std::size_t i = 0; i < rgba.size(); ++i)
        rgba[i] = static_cast<std::uint8_t>(i * 13);
    CommitProbe probe;
    const bool wrote = goc::util::write_png_rgba(path, 16, 16, rgba);
    EXPECT(probe.stayed_small());
    EXPECT(wrote);
    // The file is unchanged by the fix: signature, IHDR, one IDAT (zlib header, one
    // stored block of 16 * 65 bytes, Adler), IEND.
    EXPECT_EQ(fs::file_size(path, ec),
              static_cast<std::uintmax_t>(8 + 25 + (12 + 2 + 5 + 16 * 65 + 4) + 12));
    std::ifstream f(path, std::ios::binary);
    const Bytes png{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    f.close();
    EXPECT(png.size() > 52 && std::memcmp(png.data() + 37, "IDAT", 4) == 0);
    if (png.size() > 52) {
        EXPECT_EQ(png[41], 0x78);                 // zlib header
        EXPECT_EQ(png[43], 1);                    // final stored block
        EXPECT_EQ(png[48], 0);                    // row 0's filter byte
        EXPECT_EQ(png[50], rgba[1]);              // then the pixels
    }
    fs::remove_all(dir, ec);
}

// ---------------------------------------------------------------------------
// E2-8: the top-level counts of section 15 and of section 5's lists 1 and 8 were
// trusted up to 2,000,000 and reserved at once, whatever the payload held (288 MB at
// 144 bytes a record); a failed section-15 parse then handed the caller the empty
// vector with that capacity. One test per list, so each shows alone under --filter.
GOC_TEST(rev4_e2_8_section15_count_is_bounded_by_the_payload) {
    Bytes p;
    put_u32(p, 2000000);   // 2,000,000 records claimed, one byte of record data
    p.push_back(1);
    CommitProbe probe;
    const goc::data::Section15 s = goc::data::parse_section15(p);
    EXPECT(probe.stayed_small());
    EXPECT(!s.ok);
    EXPECT(s.records.capacity() < 64);

    // Control: a count the payload does hold still parses.
    Bytes q;
    put_u32(q, 3);
    for (int i = 0; i < 3; ++i) {
        q.push_back(1);        // tag 1: a bare PLACE13
        put_zeros(q, 13);
    }
    put_u32(q, 0);             // NameSet list
    const goc::data::Section15 t = goc::data::parse_section15(q);
    EXPECT(t.ok);
    EXPECT_EQ(t.records.size(), 3u);
}

GOC_TEST(rev4_e2_8_section5_list1_count_is_bounded_by_the_payload) {
    Bytes p;
    put_u32(p, 2000000);
    p.push_back(16);
    CommitProbe probe;
    const goc::data::Section5 s = goc::data::parse_section5(p);
    EXPECT(probe.stayed_small());
    EXPECT(!s.ok);
}

GOC_TEST(rev4_e2_8_section5_list8_count_is_bounded_by_the_payload) {
    Bytes p;
    for (int i = 0; i < 7; ++i) put_u32(p, 0);   // seven empty lists
    put_u32(p, 2000000);
    put_zeros(p, 48);
    CommitProbe probe;
    const goc::data::Section5 s = goc::data::parse_section5(p);
    EXPECT(probe.stayed_small());
    EXPECT(!s.ok);

    // Control: one tag-16 actor in list 1 and two markers in list 8.
    Bytes q;
    put_u32(q, 1);
    q.push_back(16);
    put_zeros(q, 48 + 2 + 4 + 6 + 12);
    for (int i = 0; i < 6; ++i) put_u32(q, 0);   // L2..L7
    put_u32(q, 2);
    put_zeros(q, 96);
    put_u32(q, 0);             // no mayor tail
    const goc::data::Section5 t = goc::data::parse_section5(q);
    EXPECT(t.ok);
    EXPECT_EQ(t.l1.size(), 1u);
    EXPECT_EQ(t.occupiers.size(), 2u);
}

// ---------------------------------------------------------------------------
// E2-9: the case-insensitive scan called filename().string(), which on MSVC throws for a
// name the ANSI code page cannot hold. One such file in a game folder made every lookup
// of a missing file in that folder throw instead of returning "not found".
GOC_TEST(rev4_e2_9_vfs_scan_skips_names_the_code_page_cannot_spell) {
    const fs::path dir = goctest::temp_fixture_dir("goc_rev4_vfs");
    std::error_code ec;
    fs::create_directories(dir / "Data", ec);
    {
        std::ofstream a(dir / "Data" / "Real.DAT", std::ios::binary);
        a << "x";
        // U+65E5 U+672C U+8A9E: in no single-byte Windows code page.
        const wchar_t cjk[] = {0x65E5, 0x672C, 0x8A9E, L'.', L'd', L'a', L't', 0};
        std::ofstream b(dir / "Data" / fs::path(cjk), std::ios::binary);
        b << "y";
    }
#if defined(_WIN32)
    std::printf("  ANSI code page %u\n", GetACP());
#endif
    const goc::platform::Vfs vfs(dir);
    bool threw = false;
    bool found_missing = true, found_real = false;
    try {
        found_missing = vfs.resolve("Data/Missing.dat").has_value();
        found_real = vfs.resolve("data/real.dat").has_value();
    } catch (const std::exception&) {
        threw = true;
    }
    EXPECT(!threw);
    EXPECT(!found_missing);
    EXPECT(found_real);
    bool read_threw = false;
    try {
        EXPECT(!vfs.read("Data\\Missing.dat").has_value());
    } catch (const std::exception&) {
        read_threw = true;
    }
    EXPECT(!read_threw);
    fs::remove_all(dir, ec);
}
