// Heads.dat portrait catalog + composer (§A). The catalog maps appearance
// descriptors to layered Faces\*.spr frame
// blits; the composer is the exact draw order of PersonPortrait_compose
// 0x53D690: backdrop, under-layers, head base, hair, eyes, nose, mouth,
// over-layers — each frame placed at its own .spr hotspot inside the cell.
#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "assets/pal/palette.h"
#include "assets/spr/spr.h"
#include "core/rng/rng.h"

namespace goc::assets {

struct HeadsAssembly {
    // Under-layers (body/collar/suit): per slot, variant lists of equal length.
    std::vector<std::vector<std::uint32_t>> frame_a, file_a;
    // Over-layers (hats/glasses): variant pick is COPIED from the under roll.
    std::vector<std::vector<std::uint32_t>> frame_b, file_b;
};

struct HeadsWardrobe {
    // Outfit class -> candidate assembly ids.
    std::vector<std::vector<std::uint32_t>> classes;
};

struct HeadsCategory {           // one of 14 ethnic groups
    std::vector<std::uint32_t> male_heads;
    std::vector<std::uint32_t> female_heads;
};

struct HeadsHead {               // named head archetype
    std::string faces_file;      // its Faces\*.spr (e.g. "am1.spr")
    std::uint32_t wardrobe = 0;
    // Feature slots: [0] backdrop frame, [1] head base, [2] nose base,
    // [3] eyes base, [4] hair base, [5] mouth base (+ variant counts).
    std::vector<std::uint32_t> base_frame;
    std::vector<std::uint32_t> feat_count;
    // The HEAD record's trailing u16 (+0x14 in memory)
    // = the PeopleSprites pool index (map+0x930 + 16*pool, 0x666CC0).
    std::uint16_t pool = 0;
};

// Explicit appearance (the unpacked person+36 face bits).
struct Appearance {
    std::uint32_t head = 0;      // global HEAD id
    std::uint32_t hair = 0;      // variant indices
    std::uint32_t eyes = 0;
    std::uint32_t nose = 0;
    std::uint32_t mouth = 0;
    int outfit_class = 6;        // gang suit default (occupation switch)
    std::uint32_t seed = 1;      // person id -> deterministic rolls
};

class HeadsCatalog {
public:
    // `faces_dir` = directory containing the Faces\*.spr files. Two palettes:
    // the HEAD banks (am1.spr...) are authored against the menu page BMP
    // ramps (`head_pal`), while the OUTFIT banks in the file table (msm.spr,
    // smart.spr...) are authored against game.pal (`outfit_pal`) — verified
    // frame-by-frame and visually across all 62 heads (--dump-portraits:
    // natural skin, dark suits, coloured shirts/ties); the sets are disjoint.
    // `fallback_faces_dir` (optional): tried when a referenced .spr is missing
    // from `faces_dir` — the stock install ships head 60's lucky.spr only in
    // Graphics\Interface\640\Faces, not Graphics\Menu\Faces.
    static std::optional<HeadsCatalog> load(
        const std::string& heads_dat, const std::string& faces_dir,
        const Palette& head_pal, const Palette& outfit_pal,
        const std::string& fallback_faces_dir = {});

    const std::vector<HeadsHead>& heads() const { return heads_; }
    const std::vector<HeadsCategory>& categories() const { return categories_; }

    // Variant counts for the current head (mixed-radix UI decomposition
    // fe_SaveFaceParts 0x6475D0: hair -> eyes -> nose -> mouth).
    std::uint32_t feat(std::uint32_t head_id, std::size_t slot) const;

    // Compose a cell_size x cell_size RGBA portrait (index-0 transparent).
    // Returns an empty sprite if the descriptor is out of range.
    // `photo` = the newspaper PHOTO style (0x53E090, spec §A.5/§B.4): flat
    // palette-100 fill instead of the painterly backdrop; every layer pass
    // still runs (byte-verified L186-279). Retail feeds photos from the
    // separate "Hatless" catalog (dword_7AFA04) whose ASSEMBLY DATA lacks
    // hats — that data split is un-RE'd (filed residue), so photo composes
    // ride the main catalog's assemblies.
    // The photo style composes in the palette-INDEX domain, as the
    // retail 8-bit surface does: the in-game Faces banks (the fallback dir,
    // Graphics\Interface\640\Faces — game.pal indices; a file missing
    // there reads the primary dir), the index-100 COLORFILL, every layer,
    // then 0x5D0C30 remaps the WHOLE surface through byte_7A4D78
    // (photo_remap.h) and game.pal resolves it.
    Sprite compose(const Appearance& a, int cell_size = 64,
                   bool photo = false) const;

private:
    std::vector<std::string> files_;
    std::vector<HeadsAssembly> assemblies_;
    std::vector<HeadsWardrobe> wardrobes_;
    std::vector<HeadsCategory> categories_;
    std::vector<HeadsHead> heads_;
    std::string faces_dir_;
    std::string fallback_faces_dir_;
    Palette head_pal_;
    Palette outfit_pal_;
    // Lazy Faces\*.spr cache (the original keeps a 200-slot handle cache).
    mutable std::map<std::string, std::optional<SpriteBank>> bank_cache_;

    // Identity-decoded banks (r = the palette index) for the photo
    // style's index-domain compose.
    mutable std::map<std::string, std::optional<SpriteBank>> index_cache_;

    const SpriteBank* bank(const std::string& name, bool outfit) const;
    const SpriteBank* index_bank(const std::string& name) const;
    void blit_index(std::vector<std::uint8_t>& dst, int cell,
                    const std::string& file, std::uint32_t frame) const;
    void blit_part(Sprite& dst, const std::string& file, std::uint32_t frame,
                   bool outfit) const;
};

}  // namespace goc::assets
