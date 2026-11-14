// Asset-loader tests: palette (JASC-PAL), .tyl banks, and the CityGrid built from
// the real game files. Skip gracefully if the install is absent.
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

#include "assets/pal/palette.h"
#include "assets/sound_dat.h"
#include "assets/tyl/tyl.h"
#include "core/map/city_grid.h"
#include "data/codec/dat_codec.h"
#include "data/xtx/xtx.h"
#include "data/xtx/xtx_tables.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::data::Bytes;

namespace {
std::optional<Bytes> read_file(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    if (!f) return std::nullopt;
    return Bytes((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}
fs::path gfx() { return fs::path(GOC_GAME_ROOT) / "Graphics"; }
}  // namespace

GOC_TEST(palette_loads_256_entries) {
    std::error_code ec;
    fs::path p = gfx() / "game.pal";
    if (!fs::exists(p, ec)) { std::printf("  [skip] no game.pal\n"); return; }
    auto pal = goc::assets::Palette::load_jasc(p.string());
    EXPECT(pal.has_value());
    if (pal) {
        EXPECT_EQ(pal->entries()[0].a, 0u);    // index 0 transparent
        EXPECT_EQ(pal->entries()[1].a, 255u);
    }
}

GOC_TEST(maptiles_decode_80_tiles) {
    std::error_code ec;
    fs::path p = gfx() / "game.pal";
    if (!fs::exists(p, ec)) { std::printf("  [skip] no install\n"); return; }
    auto pal = goc::assets::Palette::load_jasc(p.string());
    EXPECT(pal.has_value());
    if (!pal) return;
    auto bank = goc::assets::TileBank::load_fixed((gfx() / "Map Graphics" / "maptiles.tyl").string(),
                                                  32, 32, *pal);
    EXPECT(bank.has_value());
    if (bank) {
        EXPECT_EQ(bank->size(), 80u);
        EXPECT_EQ((*bank)[0].w, 32);
        EXPECT_EQ((*bank)[0].h, 32);
    }
}

GOC_TEST(locations_tyl_records) {
    std::error_code ec;
    fs::path p = gfx() / "game.pal";
    if (!fs::exists(p, ec)) { std::printf("  [skip] no install\n"); return; }
    auto pal = goc::assets::Palette::load_jasc(p.string());
    if (!pal) return;
    auto bank = goc::assets::TileBank::load_locations(
        (gfx() / "Map Graphics" / "locations.tyl").string(), *pal);
    EXPECT(bank.has_value());
    if (bank) EXPECT_EQ(bank->size(), 3103u);  // 3189884 / 1028
}

GOC_TEST(citygrid_selfcheck_all_scenes) {
    const fs::path dir = fs::path(GOC_GAME_ROOT) / "Scenarios";
    std::error_code ec;
    if (!fs::is_directory(dir, ec)) { std::printf("  [skip] no install\n"); return; }
    const char* scenes[] = {"Scene1", "Scene2", "Scene3", "Scene4", "Scene5",
                            "Scene6", "Scene7", "Scene8", "Scene9", "Scene10"};
    for (const char* s : scenes) {
        auto raw = read_file(dir / (std::string(s) + ".dat"));
        if (!raw) continue;
        Bytes d = goc::data::decompress(*raw);
        std::vector<goc::data::Section> secs;
        goc::data::parse_sections(d, secs);
        const goc::data::Section* s2 = nullptr;
        for (const auto& sec : secs) if (sec.id == 2) s2 = &sec;
        EXPECT(s2 != nullptr);
        if (!s2) continue;
        auto grid = goc::core::CityGrid::from_section2(s2->data);
        EXPECT(grid.has_value());  // nullopt would mean the walk desynced
        if (grid) {
            EXPECT_EQ(grid->cell_count(), static_cast<std::size_t>(grid->width()) * grid->height() * 25);
        }
    }
}

GOC_TEST(sounddat_clips_tile_and_decode) {
    std::error_code ec;
    fs::path p = fs::path(GOC_GAME_ROOT) / "Sound" / "Sound.dat";
    if (!fs::exists(p, ec)) { std::printf("  [skip] no Sound.dat\n"); return; }
    auto sd = goc::assets::SoundDat::load(p.string());
    EXPECT(sd.has_value());
    if (!sd) return;
    // Stock archive: 75 clips at 22050 Hz (oracle probe_sounddat.py).
    EXPECT_EQ(sd->size(), 75u);
    EXPECT_EQ(sd->sample_rate(), 22050);
    // Every clip has PCM and non-silent content (indices ascend 0..n-1).
    int nonsilent = 0;
    for (std::size_t i = 0; i < sd->size(); ++i) {
        const auto& c = sd->clip(i);
        EXPECT(!c.pcm.empty());
        std::int16_t peak = 0;
        for (std::size_t k = 0; k < c.pcm.size() && k < 4000; ++k) {
            const std::int16_t v = c.pcm[k] < 0 ? -c.pcm[k] : c.pcm[k];
            if (v > peak) peak = v;
        }
        if (peak > 256) ++nonsilent;
    }
    EXPECT(nonsilent >= 70);   // essentially all clips carry audio
    std::printf("  Sound.dat: %zu clips, %d non-silent @ %d Hz\n", sd->size(),
                nonsilent, sd->sample_rate());
}

GOC_TEST(economics_table_file_order) {
    std::error_code ec;
    fs::path p = fs::path(GOC_GAME_ROOT) / "Data" / "Economics.xtx";
    if (!fs::exists(p, ec)) { std::printf("  [skip] no Economics.xtx\n"); return; }
    auto raw = read_file(p);
    if (!raw) return;
    Bytes decoded = goc::data::xtx_decode(*raw);
    std::string text(decoded.begin(), decoded.end());
    auto tbl = goc::data::EconomicsTable::parse(text);
    EXPECT(tbl.has_value());
    if (tbl) {
        EXPECT_EQ(tbl->size(), 171u);          // 171 legal businesses
        EXPECT(tbl->rows()[0].name == "Accountants");
        // File order, not alphabetical: kinds confirmed live 57=Gym, 91=Pool hall.
        if (tbl->size() > 91) {
            EXPECT(tbl->rows()[57].name == "Gym");
            EXPECT(tbl->rows()[91].name == "Pool hall");
        }
    }
}
