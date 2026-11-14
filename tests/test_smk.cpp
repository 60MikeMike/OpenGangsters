// Smacker playback test: decode the first frames of a stock cutscene reel
// (libsmacker) and validate dimensions, pacing and audio extraction; plus
// the corrupt-reel fixture ladder (interior corruption must degrade
// to a graceful skip, never an out-of-bounds write).
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "game/smk_player.h"
#include "test_framework.h"

namespace fs = std::filesystem;

GOC_TEST(smk_decodes_stock_cutscene) {
    const fs::path intro = fs::path(GOC_GAME_ROOT) / "Video" / "CUT" / "INTRO.SMK";
    std::error_code ec;
    if (!fs::exists(intro, ec)) { std::printf("  (skipped: no install)\n"); return; }

    goc::game::SmkPlayer v;
    EXPECT(v.open(intro.string()));
    if (!v.is_open()) return;
    EXPECT(v.width() > 0);
    EXPECT(v.height() > 0);
    EXPECT(v.us_per_frame() > 1000.0);   // sane frame pacing

    goc::present::Framebuffer fb;
    std::vector<std::int16_t> pcm;
    int decoded = 0;
    for (int i = 0; i < 24 && v.next_frame(fb, pcm); ++i) ++decoded;
    std::printf("  %dx%d usf=%.0f decoded=%d audio=%zu samples (rate %d ch %d)\n",
                v.width(), v.height(), v.us_per_frame(), decoded, pcm.size(),
                v.audio_rate(), v.audio_channels());
    EXPECT(decoded == 24);
    EXPECT_EQ(fb.w, v.width());
    EXPECT_EQ(fb.h, v.height());
    // A real movie frame is not a flat colour: expect some pixel variance.
    bool varied = false;
    for (std::size_t i = 1; i < fb.px.size() && !varied; ++i)
        if (fb.px[i].r != fb.px[0].r || fb.px[i].g != fb.px[0].g) varied = true;
    EXPECT(varied);
    if (v.has_audio()) EXPECT(!pcm.empty());
}

// predecode_audio (the reel-skip-delay fix): pass 1 extracts the whole
// audio track with the video decode disabled, then rewinds. The contract:
// identical PCM to the old frame-by-frame walk, byte-identical frame 0
// after the rewind (the internal palette/plane stay pristine because the
// disabled walk never touches them), the same frame count on the visual
// pass, and no PCM re-emitted during it.
GOC_TEST(smk_predecode_audio_matches_streamed_walk) {
    const fs::path reel = fs::path(GOC_GAME_ROOT) / "Video" / "CUT" / "EIDOS.SMK";
    std::error_code ec;
    if (!fs::exists(reel, ec)) { std::printf("  (skipped: no install)\n"); return; }

    // Reference: the streamed walk (video + audio per frame, as the old
    // probe did), snapshotting frame 0's pixels.
    goc::game::SmkPlayer a;
    EXPECT(a.open(reel.string()));
    if (!a.is_open()) return;
    goc::present::Framebuffer fa;
    std::vector<std::int16_t> pcm_ref;
    std::vector<goc::assets::Rgba> first_ref;
    int frames_ref = 0;
    while (a.next_frame(fa, pcm_ref)) {
        if (frames_ref == 0) first_ref = fa.px;
        ++frames_ref;
    }
    EXPECT(frames_ref > 0);
    EXPECT(!first_ref.empty());

    // Fix path: predecode then the visual pass.
    goc::game::SmkPlayer b;
    EXPECT(b.open(reel.string()));
    if (!b.is_open()) return;
    std::vector<std::int16_t> pcm_pre;
    EXPECT(b.predecode_audio(pcm_pre));
    EXPECT_EQ(pcm_pre.size(), pcm_ref.size());
    EXPECT(pcm_pre == pcm_ref);

    goc::present::Framebuffer fb;
    std::vector<std::int16_t> sink;
    int frames_vis = 0;
    bool first_identical = false;
    while (b.next_frame(fb, sink)) {
        if (frames_vis == 0) {
            first_identical = fb.px.size() == first_ref.size();
            for (std::size_t i = 0; i < fb.px.size() && first_identical; ++i)
                if (fb.px[i].r != first_ref[i].r ||
                    fb.px[i].g != first_ref[i].g ||
                    fb.px[i].b != first_ref[i].b)
                    first_identical = false;
        }
        ++frames_vis;
    }
    std::printf("  frames=%d pcm=%zu samples, frame0 %s\n", frames_vis,
                pcm_pre.size(), first_identical ? "identical" : "DIFFERS");
    EXPECT(first_identical);
    EXPECT_EQ(frames_vis, frames_ref);
    EXPECT(sink.empty());   // the visual pass must not re-emit PCM
}

// ---- corrupt-reel fixtures -------------------------------------------
// The robustness round-8 repro (01, legs
// i4d/i4e): a reel whose header + frame index are valid while interior
// compressed-audio data is bit-rotted OPENED fine and then crashed the
// boot-prefetch worker with an out-of-bounds write in smk_render_audio
// (four ignored smk_huff8_build returns + the unclamped packet
// buffer_size). Post-hardening contract, pinned here: interior corruption
// = a decode ERROR = end-of-reel (skip), exactly as graceful as the
// missing / bad-signature / truncated classes — on BOTH the predecode
// (boot-prefetch) path and the frame-by-frame streaming path.
//
// Fixtures are generated programmatically per run (the robustness lane's
// corruption recipe): copy a stock reel, then overwrite 64 KB with 0xA5 at
// the 50% offset (rot), truncate the container (trunc), emit pure garbage
// (garbage), and patch implausible header fields (dims/frames) — nothing
// binary is committed to the repo.

namespace {

fs::path smk_fixture_dir() {
    const fs::path dir = goctest::temp_fixture_dir("goc_smk_r8_fixtures");
    std::error_code ec;
    fs::create_directories(dir, ec);
    return dir;
}

bool smk_write_bytes(const fs::path& p, const std::vector<std::uint8_t>& b) {
    std::ofstream f(p, std::ios::binary | std::ios::trunc);
    if (!f) return false;
    f.write(reinterpret_cast<const char*>(b.data()),
            static_cast<std::streamsize>(b.size()));
    return static_cast<bool>(f);
}

std::vector<std::uint8_t> smk_read_bytes(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    std::vector<std::uint8_t> b((std::istreambuf_iterator<char>(f)),
                                std::istreambuf_iterator<char>());
    return b;
}

std::uint32_t smk_u32(const std::vector<std::uint8_t>& b, std::size_t at) {
    return static_cast<std::uint32_t>(b[at]) |
           (static_cast<std::uint32_t>(b[at + 1]) << 8) |
           (static_cast<std::uint32_t>(b[at + 2]) << 16) |
           (static_cast<std::uint32_t>(b[at + 3]) << 24);
}

// Locate the track-0 audio RECORD inside the first frame chunk (>= frame 1)
// that carries one, so a fixture can corrupt a specific field of the packet
// while the container stays structurally valid. Layout (docs upstream +
// smacker.c smk_open_generic): 104-byte header, then (f+ring) u32 chunk
// sizes (low 2 bits are flags), (f+ring) frame-type bytes, the hufftree
// chunk, then the frame chunks; inside a chunk a palette record (4 * first
// byte long) precedes the audio records, each led by a u32 record size.
// Returns 0 when not found (caller EXPECTs non-zero).
std::size_t smk_find_audio_record(const std::vector<std::uint8_t>& b) {
    if (b.size() < 104) return 0;
    const std::uint32_t f = smk_u32(b, 12);
    const std::uint32_t ring = smk_u32(b, 20) & 0x01;
    const std::uint32_t n = f + ring;
    const std::size_t sizes_at = 104;
    const std::size_t types_at = sizes_at + static_cast<std::size_t>(n) * 4;
    const std::uint32_t tree_size = smk_u32(b, 52);
    std::size_t data_at = types_at + n + tree_size;
    if (types_at + n > b.size()) return 0;
    for (std::uint32_t k = 0; k < n; ++k) {
        const std::uint32_t chunk =
            smk_u32(b, sizes_at + static_cast<std::size_t>(k) * 4) & 0xFFFFFFFCu;
        if (k >= 1) {
            const std::uint8_t type = b[types_at + k];
            std::size_t p = data_at;
            if (type & 0x01) p += 4 * static_cast<std::size_t>(b[p]);
            if ((type & 0x02) && p + 8 <= b.size()) return p;
        }
        data_at += chunk;
        if (data_at > b.size()) return 0;
    }
    return 0;
}

}  // namespace

GOC_TEST(smk_corrupt_reel_fixture_ladder_r8_01) {
    const fs::path reel = fs::path(GOC_GAME_ROOT) / "Video" / "CUT" / "EIDOS.SMK";
    std::error_code ec;
    if (!fs::exists(reel, ec)) { std::printf("  (skipped: no install)\n"); return; }

    const std::vector<std::uint8_t> pristine = smk_read_bytes(reel);
    EXPECT(pristine.size() > 256 * 1024);   // sane stock reel
    if (pristine.size() <= 256 * 1024) return;

    const fs::path dir = smk_fixture_dir();
    const fs::path f_copy = dir / "copy.smk";
    const fs::path f_rot = dir / "rot.smk";
    const fs::path f_trunc = dir / "trunc.smk";
    const fs::path f_garbage = dir / "garbage.smk";
    const fs::path f_hdr_dims = dir / "hdr_dims.smk";
    const fs::path f_hdr_frames = dir / "hdr_frames.smk";
    const fs::path f_missing = dir / "no_such_reel.smk";

    // rot: the i4d class — 64 KB of 0xA5 at the 50% offset (header + frame
    // index pristine, interior chunk data destroyed).
    {
        std::vector<std::uint8_t> b = pristine;
        const std::size_t at = b.size() / 2;
        const std::size_t len = std::min<std::size_t>(65536, b.size() - at);
        for (std::size_t i = 0; i < len; ++i) b[at + i] = 0xA5;
        EXPECT(smk_write_bytes(f_rot, b));
    }
    // trunc: the i4b INTRO class — first 100,000 bytes of the container.
    {
        std::vector<std::uint8_t> b(pristine.begin(), pristine.begin() + 100000);
        EXPECT(smk_write_bytes(f_trunc, b));
    }
    // garbage: the i4b EIDOS class — 4 KB of 0xA5, no signature.
    {
        std::vector<std::uint8_t> b(4096, 0xA5);
        EXPECT(smk_write_bytes(f_garbage, b));
    }
    // hdr_dims / hdr_frames: valid signature, implausible header fields
    // (width u32 at +4; frame count u32 at +12) — the open-path hardening.
    {
        std::vector<std::uint8_t> b = pristine;
        b[4] = b[5] = b[6] = b[7] = 0xA5;   // width 0xA5A5A5A5
        EXPECT(smk_write_bytes(f_hdr_dims, b));
        std::vector<std::uint8_t> c = pristine;
        c[12] = c[13] = c[14] = c[15] = 0;  // zero frames
        EXPECT(smk_write_bytes(f_hdr_frames, c));
    }
    // copy: untouched control — proves the fixture method itself is sound.
    EXPECT(smk_write_bytes(f_copy, pristine));

    // -- control: the pristine copy opens and decodes (valid -> plays) ------
    {
        goc::game::SmkPlayer v;
        EXPECT(v.open(f_copy.string()));
        goc::present::Framebuffer fb;
        std::vector<std::int16_t> pcm;
        EXPECT(v.next_frame(fb, pcm));
        EXPECT(!v.decode_error());
    }

    // -- corrupt audio (rot), PREDECODE path: the exact crash shape ---
    // The reel must OPEN (header valid) and the pass-1 audio walk — what the
    // boot-prefetch worker runs — must fail SOFT: false return, the error
    // latched, the player finished, no out-of-bounds write (pre-hardening
    // this call was the 0xC0000005).
    {
        goc::game::SmkPlayer v;
        EXPECT(v.open(f_rot.string()));
        std::vector<std::int16_t> pcm;
        EXPECT(!v.predecode_audio(pcm));
        EXPECT(v.decode_error());
        EXPECT(v.finished());
        goc::present::Framebuffer fb;
        std::vector<std::int16_t> sink;
        EXPECT(!v.next_frame(fb, sink));   // skip latch holds after the error
        std::printf("  rot/predecode: open ok, decode error latched (partial pcm %zu)\n",
                    pcm.size());
    }

    // -- corrupt audio (rot), STREAMING path: frame-by-frame playback -------
    // The pristine front half delivers frames; the rot region turns into a
    // decode error = end-of-reel (NOT a crash, NOT a full natural finish).
    {
        goc::game::SmkPlayer v;
        EXPECT(v.open(f_rot.string()));
        goc::present::Framebuffer fb;
        std::vector<std::int16_t> pcm;
        int decoded = 0;
        while (v.next_frame(fb, pcm)) {
            pcm.clear();
            ++decoded;
        }
        EXPECT(decoded > 0);               // interior corruption: front plays
        EXPECT(v.decode_error());          // ended by damage, not naturally
        EXPECT(v.finished());
        std::printf("  rot/streaming: %d frames then decode error (graceful)\n",
                    decoded);
    }

    // -- surgical DPCM fixtures: the two NAMED root causes ------------
    // The 64 KB rot above fails at the first corrupt record boundary; these
    // two keep the container walk VALID and poison only the compressed
    // audio packet, driving the decode all the way into smk_render_audio —
    // the exact pre-fix crash site.
    {
        const std::size_t rec = smk_find_audio_record(pristine);
        EXPECT(rec != 0);
        if (rec != 0) {
            const std::uint32_t rec_size = smk_u32(pristine, rec);
            EXPECT(rec_size >= 12);

            // (a) unpacked buffer_size 0xA5A5A5A5 (root cause b: the
            // corruption-controlled size was never clamped to max_buffer —
            // pre-fix the DPCM loop wrote ~2.8 GB past the allocation).
            const fs::path f_dpcm_size = dir / "dpcm_size.smk";
            std::vector<std::uint8_t> b = pristine;
            b[rec + 4] = b[rec + 5] = b[rec + 6] = b[rec + 7] = 0xA5;
            EXPECT(smk_write_bytes(f_dpcm_size, b));

            // (b) all-ones huff bitstream, sizes intact (root cause a: the
            // four smk_huff8_build returns were ignored and the garbage
            // trees walked). 0xFF makes every tree bit a BRANCH, so the
            // build deterministically overruns the 511-entry cap and FAILS
            // — pre-fix that failure was ignored and smk_huff8_lookup
            // walked the half-built stack array.
            const fs::path f_dpcm_tree = dir / "dpcm_tree.smk";
            std::vector<std::uint8_t> c = pristine;
            for (std::size_t i = rec + 8;
                 i < rec + rec_size && i < c.size(); ++i)
                c[i] = 0xFF;
            EXPECT(smk_write_bytes(f_dpcm_tree, c));

            for (const fs::path* fx : {&f_dpcm_size, &f_dpcm_tree}) {
                // predecode (boot-prefetch) path
                goc::game::SmkPlayer v;
                EXPECT(v.open(fx->string()));
                std::vector<std::int16_t> pcm;
                EXPECT(!v.predecode_audio(pcm));
                EXPECT(v.decode_error());
                // streaming path
                goc::game::SmkPlayer w;
                EXPECT(w.open(fx->string()));
                goc::present::Framebuffer fb;
                std::vector<std::int16_t> sink;
                int decoded = 0;
                while (w.next_frame(fb, sink)) {
                    sink.clear();
                    ++decoded;
                }
                EXPECT(decoded > 0);
                EXPECT(w.decode_error());
                std::printf("  %s: predecode+streaming both error soft "
                            "(%d frames first)\n",
                            fx->filename().string().c_str(), decoded);
            }
        }
    }

    // -- truncated container -> rejected at open (skip) ---------------------
    {
        goc::game::SmkPlayer v;
        EXPECT(!v.open(f_trunc.string()));
        EXPECT(!v.is_open());
    }
    // -- garbage / bad signature -> rejected at open (skip) -----------------
    {
        goc::game::SmkPlayer v;
        EXPECT(!v.open(f_garbage.string()));
    }
    // -- implausible header fields -> rejected at open (hardening) ----------
    {
        goc::game::SmkPlayer v;
        EXPECT(!v.open(f_hdr_dims.string()));
        goc::game::SmkPlayer w;
        EXPECT(!w.open(f_hdr_frames.string()));
    }
    // -- missing file -> rejected at open (skip) ----------------------------
    {
        goc::game::SmkPlayer v;
        EXPECT(!v.open(f_missing.string()));
    }

    fs::remove_all(dir, ec);   // best-effort fixture cleanup
}
