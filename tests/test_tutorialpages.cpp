// Tutorial front-end data contracts (wave-6 tutorial-page lane
// K1-K7): the Data\Tutorial.xtx menu manifest (loader 0x648500 — same
// grammar as Scenario.xtx) and the Tutorials\Tutorial%i.xtx briefing page
// list (Tutorial_loadOverview 0x64A0E0: `count`, then per page {BMP path,
// WAV path} — string tokens run to TAB/CR/LF, so the slide names keep
// their interior spaces: "Tutorials\BMP\00000 Logo.bmp").
#include <cstdio>
#include <filesystem>
#include <string>

#include "data/xtx/scenario_manifest.h"
#include "platform/audio/audio.h"
#include "test_framework.h"

namespace fs = std::filesystem;

// Synthetic page list: the retail token semantics (comment lines skipped,
// spaces INSIDE a token survive, count line honoured).
GOC_TEST(tutpages_parse_synthetic) {
    const std::string text =
        "###############\n"
        "#Number of BMPs\n"
        "###############\n"
        "3\n"
        "\n"
        "# BMP, followed by WAV\n"
        "\n"
        "Tutorials\\BMP\\00000 Logo.bmp\n"
        "Tutorials\\WAV\\00000.wav\n"
        "Tutorials\\BMP\\00100 Gang Organiser.bmp\n"
        "Tutorials\\WAV\\00100.wav\n"
        "Tutorials\\BMP\\00200 Game Options.bmp\n"
        "Tutorials\\WAV\\00200.wav\n";
    auto l = goc::data::TutorialPageList::parse(text);
    EXPECT(l.has_value());
    if (!l) return;
    EXPECT_EQ(l->pages().size(), 3u);
    if (l->pages().size() == 3) {
        // Interior space preserved (the whitespace-token manifest reader
        // would have split "00000 Logo.bmp" — this parser must not).
        EXPECT(l->pages()[0].bmp == "Tutorials\\BMP\\00000 Logo.bmp");
        EXPECT(l->pages()[0].wav == "Tutorials\\WAV\\00000.wav");
        EXPECT(l->pages()[2].bmp == "Tutorials\\BMP\\00200 Game Options.bmp");
    }
    // A truncated file yields the pairs that fit (loader zero-fail model);
    // count larger than the data must not fabricate entries.
    const std::string trunc = "5\nA.bmp\nA.wav\nB.bmp\n";
    auto t = goc::data::TutorialPageList::parse(trunc);
    EXPECT(t.has_value());
    if (t) EXPECT_EQ(t->pages().size(), 1u);
    // Garbage/no-count files refuse.
    EXPECT(!goc::data::TutorialPageList::parse("").has_value());
    EXPECT(!goc::data::TutorialPageList::parse("0\n").has_value());
}

// Data\Tutorial.xtx — the page-11 listbox source (K2): 4 stock entries,
// titles + descriptions + Tutorial%i.dat, parsed by the SAME manifest
// grammar as Scenario.xtx (identical 1090-byte loaders).
GOC_TEST(tutmanifest_stock_4_entries) {
    const fs::path p = fs::path(GOC_GAME_ROOT) / "Data" / "Tutorial.xtx";
    std::error_code ec;
    if (!fs::exists(p, ec)) { std::printf("  [skip] no Tutorial.xtx\n"); return; }
    auto m = goc::data::ScenarioManifest::load(p.string());
    EXPECT(m.has_value());
    if (!m) return;
    EXPECT_EQ(m->entries().size(), 4u);
    if (m->entries().size() != 4) return;
    EXPECT(m->entries()[0].display == "Tutorial 1: The Gang Organizer.");
    EXPECT(m->entries()[1].display == "Tutorial 2: The First Working Week.");
    EXPECT(m->entries()[2].display == "Tutorial 3: Expanding Further.");
    EXPECT(m->entries()[3].display ==
           "Tutorial 4: Action in the Working Week.");
    EXPECT(m->entries()[0].dat_file == "Tutorial1.dat");
    EXPECT(m->entries()[3].dat_file == "Tutorial4.dat");
    // Bracket description: title line + '~'->newline + the body sentence.
    EXPECT(m->entries()[0].description.find("Gang Organizer") !=
           std::string::npos);
    EXPECT(m->entries()[0].description.find('\n') != std::string::npos);
    // by_stem drives the page-11 row titles + desc panel.
    EXPECT(m->by_stem("Tutorial1") != nullptr);
    EXPECT(m->by_stem("tutorial4") != nullptr);   // case-insensitive
    EXPECT(m->by_stem("Tutorial9") == nullptr);
}

// Tutorials\Tutorial1.xtx — the 50-slide Overview deck (K6): every {BMP,
// WAV} pair resolves to a real file in the install (the deck is complete:
// 50 + 50 shipped assets).
GOC_TEST(tutpages_stock_deck_complete) {
    const fs::path root = fs::path(GOC_GAME_ROOT);
    const fs::path p = root / "Tutorials" / "Tutorial1.xtx";
    std::error_code ec;
    if (!fs::exists(p, ec)) { std::printf("  [skip] no Tutorial1.xtx\n"); return; }
    auto l = goc::data::TutorialPageList::load(p.string());
    EXPECT(l.has_value());
    if (!l) return;
    EXPECT_EQ(l->pages().size(), 50u);
    if (l->pages().empty()) return;
    EXPECT(l->pages().front().bmp == "Tutorials\\BMP\\00000 Logo.bmp");
    EXPECT(l->pages().front().wav == "Tutorials\\WAV\\00000.wav");
    EXPECT(l->pages().back().bmp == "Tutorials\\BMP\\00924 End.bmp");
    EXPECT(l->pages().back().wav == "Tutorials\\WAV\\00924.wav");
    std::size_t missing = 0;
    for (const goc::data::TutorialPage& pg : l->pages()) {
        std::string b = pg.bmp, w = pg.wav;
        for (char& c : b) if (c == '\\') c = '/';
        for (char& c : w) if (c == '\\') c = '/';
        if (!fs::exists(root / b, ec)) ++missing;
        if (!fs::exists(root / w, ec)) ++missing;
    }
    EXPECT_EQ(missing, 0u);
}

// Narration asset contract (K6): the slide WAVs are 22 050 Hz 16-bit mono
// (the retail wave-player start passes {22050,...}; verified
// the whole set) — the recode's RIFF walk must decode them.
GOC_TEST(tutpages_narration_wav_decodes) {
    const fs::path p =
        fs::path(GOC_GAME_ROOT) / "Tutorials" / "WAV" / "00000.WAV";
    std::error_code ec;
    if (!fs::exists(p, ec)) { std::printf("  [skip] no 00000.WAV\n"); return; }
    const goc::platform::SoundBuffer s =
        goc::platform::load_wav_sound(p.string());
    EXPECT(s.valid());
    EXPECT_EQ(s.freq, 22050);
    EXPECT_EQ(s.channels, 1);
    // ~9.6 s of narration (422 902-byte file): sane duration band, so the
    // "buttons appear when the voice drains" gate has real audio to wait
    // for (0x63BD00 page-18 watch).
    const double secs =
        static_cast<double>(s.pcm.size()) / 2.0 / 22050.0;
    EXPECT(secs > 3.0 && secs < 60.0);
}
