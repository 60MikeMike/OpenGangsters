#include "assets/heads/heads.h"

#include <array>

#include "assets/heads/photo_remap.h"

#include <cstring>
#include <fstream>

namespace goc::assets {

namespace {

// Little cursor over the Heads.dat bytes; hard-fails by returning false.
struct Cur {
    const std::uint8_t* p = nullptr;
    std::size_t n = 0;
    std::size_t off = 0;

    bool u32(std::uint32_t& v) {
        if (off + 4 > n) return false;
        std::memcpy(&v, p + off, 4);
        off += 4;
        return true;
    }
    bool u16(std::uint16_t& v) {
        if (off + 2 > n) return false;
        std::memcpy(&v, p + off, 2);
        off += 2;
        return true;
    }
    bool str(std::string& s) {
        std::uint32_t len = 0;
        if (!u32(len) || len > 260 || off + len > n) return false;
        s.assign(reinterpret_cast<const char*>(p + off), len);
        while (!s.empty() && s.back() == '\0') s.pop_back();
        off += len;
        return true;
    }
    bool list(std::vector<std::uint32_t>& v, std::uint32_t count) {
        if (count > 4096) return false;
        v.resize(count);
        for (std::uint32_t i = 0; i < count; ++i)
            if (!u32(v[i])) return false;
        return true;
    }
};

}  // namespace

std::optional<HeadsCatalog> HeadsCatalog::load(
    const std::string& heads_dat, const std::string& faces_dir,
    const Palette& head_pal, const Palette& outfit_pal,
    const std::string& fallback_faces_dir) {
    std::ifstream f(heads_dat, std::ios::binary);
    if (!f) return std::nullopt;
    std::vector<std::uint8_t> data((std::istreambuf_iterator<char>(f)),
                                   std::istreambuf_iterator<char>());
    Cur c{data.data(), data.size(), 0};

    const auto with_slash = [](std::string d) {
        if (!d.empty() && d.back() != '/' && d.back() != '\\') d += '/';
        return d;
    };
    HeadsCatalog cat;
    cat.faces_dir_ = with_slash(faces_dir);
    cat.fallback_faces_dir_ = with_slash(fallback_faces_dir);
    cat.head_pal_ = head_pal;
    cat.outfit_pal_ = outfit_pal;

    // File-name table (0x713950 L43-64).
    std::uint32_t n = 0;
    if (!c.u32(n) || n > 4096) return std::nullopt;
    cat.files_.resize(n);
    for (auto& s : cat.files_)
        if (!c.str(s)) return std::nullopt;

    // Assemblies (0x713360).
    if (!c.u32(n) || n > 4096) return std::nullopt;
    cat.assemblies_.resize(n);
    for (HeadsAssembly& a : cat.assemblies_) {
        std::uint32_t na = 0;
        std::vector<std::uint32_t> len_a;
        if (!c.u32(na) || na > 64 || !c.list(len_a, na)) return std::nullopt;
        a.frame_a.resize(na);
        for (std::uint32_t i = 0; i < na; ++i)
            if (!c.list(a.frame_a[i], len_a[i])) return std::nullopt;
        a.file_a.resize(na);
        for (std::uint32_t i = 0; i < na; ++i)
            if (!c.list(a.file_a[i], len_a[i])) return std::nullopt;
        std::uint32_t nb = 0;
        std::vector<std::uint32_t> len_b;
        if (!c.u32(nb) || nb > 64 || !c.list(len_b, nb)) return std::nullopt;
        a.frame_b.resize(nb);
        for (std::uint32_t i = 0; i < nb; ++i)
            if (!c.list(a.frame_b[i], len_b[i])) return std::nullopt;
        a.file_b.resize(nb);
        for (std::uint32_t i = 0; i < nb; ++i)
            if (!c.list(a.file_b[i], len_b[i])) return std::nullopt;
    }

    // Wardrobes (0x713700).
    if (!c.u32(n) || n > 4096) return std::nullopt;
    cat.wardrobes_.resize(n);
    for (HeadsWardrobe& w : cat.wardrobes_) {
        std::uint32_t nc = 0;
        if (!c.u32(nc) || nc > 64) return std::nullopt;
        w.classes.resize(nc);
        for (auto& cls : w.classes) {
            std::uint32_t cn = 0;
            if (!c.u32(cn) || !c.list(cls, cn)) return std::nullopt;
        }
    }

    // Categories (0x712FA0; 14 ethnic groups).
    if (!c.u32(n) || n > 64) return std::nullopt;
    cat.categories_.resize(n);
    for (HeadsCategory& g : cat.categories_) {
        std::uint32_t cn = 0;
        if (!c.u32(cn) || !c.list(g.male_heads, cn)) return std::nullopt;
        if (!c.u32(cn) || !c.list(g.female_heads, cn)) return std::nullopt;
    }

    // Heads (0x7130B0).
    if (!c.u32(n) || n > 4096) return std::nullopt;
    cat.heads_.resize(n);
    for (HeadsHead& h : cat.heads_) {
        if (!c.str(h.faces_file)) return std::nullopt;
        std::uint32_t nf = 0;
        if (!c.u32(h.wardrobe) || !c.u32(nf) || nf > 16) return std::nullopt;
        if (!c.list(h.base_frame, nf) || !c.list(h.feat_count, nf))
            return std::nullopt;
        // +0x14 = the PeopleSprites pool index that
        // 0x666CC0 picks the body type from (0..5 in the stock file).
        if (!c.u16(h.pool)) return std::nullopt;
    }
    return cat;
}

std::uint32_t HeadsCatalog::feat(std::uint32_t head_id, std::size_t slot) const {
    if (head_id >= heads_.size()) return 1;
    const auto& fc = heads_[head_id].feat_count;
    if (slot >= fc.size() || fc[slot] == 0) return 1;
    return fc[slot];
}

const SpriteBank* HeadsCatalog::bank(const std::string& name, bool outfit) const {
    auto it = bank_cache_.find(name);
    if (it == bank_cache_.end()) {
        std::optional<SpriteBank> b = SpriteBank::load(
            faces_dir_ + name, outfit ? outfit_pal_ : head_pal_);
        // Not every referenced .spr ships in the primary Faces dir: head 60's
        // lucky.spr only exists under Graphics\Interface\640\Faces. Those
        // in-game interface banks are authored against game.pal, not the menu
        // BMP ramps (lucky.spr fr0 is a full pre-composed portrait — natural
        // skin under game.pal, garbage under the menu ramps).
        if (!b && !fallback_faces_dir_.empty())
            b = SpriteBank::load(fallback_faces_dir_ + name, outfit_pal_);
        it = bank_cache_.emplace(name, std::move(b)).first;
    }
    return it->second ? &*it->second : nullptr;
}

const SpriteBank* HeadsCatalog::index_bank(const std::string& name) const {
    auto it = index_cache_.find(name);
    if (it == index_cache_.end()) {
        // Identity palette: entry i = {i,0,0}; the decoder keeps index 0
        // transparent (a = 0).
        std::array<Rgba, 256> ent{};
        for (std::size_t i = 0; i < ent.size(); ++i)
            ent[i] = Rgba{static_cast<std::uint8_t>(i), 0, 0, 255};
        const Palette id = Palette::from_entries(ent, true);
        std::optional<SpriteBank> b;
        if (!fallback_faces_dir_.empty())
            b = SpriteBank::load(fallback_faces_dir_ + name, id);
        if (!b) b = SpriteBank::load(faces_dir_ + name, id);
        it = index_cache_.emplace(name, std::move(b)).first;
    }
    return it->second ? &*it->second : nullptr;
}

void HeadsCatalog::blit_index(std::vector<std::uint8_t>& dst, int cell,
                              const std::string& file,
                              std::uint32_t frame) const {
    const SpriteBank* b = index_bank(file);
    if (!b || frame >= b->size()) return;
    const Sprite& s = (*b)[frame];
    if (s.w <= 0 || s.h <= 0 ||
        static_cast<long long>(s.w) * s.h > 6400)   // reader rejects > 80x80
        return;
    for (int y = 0; y < s.h; ++y) {
        const int dy = s.hotspot_y + y;
        if (dy < 0 || dy >= cell) continue;
        for (int x = 0; x < s.w; ++x) {
            const int dx = s.hotspot_x + x;
            if (dx < 0 || dx >= cell) continue;
            const Rgba c = s.pixels[static_cast<std::size_t>(y) * s.w + x];
            if (c.a == 0) continue;   // index 0: the colour key
            dst[static_cast<std::size_t>(dy) * cell + dx] = c.r;
        }
    }
}

// One layer blit: frame placed at its own signed hotspot (composer calls use
// x=y=0; hotspots position the parts — spec §A.5), index-0 transparent.
void HeadsCatalog::blit_part(Sprite& dst, const std::string& file,
                             std::uint32_t frame, bool outfit) const {
    const SpriteBank* b = bank(file, outfit);
    if (!b || frame >= b->size()) return;
    const Sprite& s = (*b)[frame];
    if (s.w <= 0 || s.h <= 0 ||
        static_cast<long long>(s.w) * s.h > 6400)   // reader rejects > 80x80
        return;
    for (int y = 0; y < s.h; ++y) {
        const int dy = s.hotspot_y + y;
        if (dy < 0 || dy >= dst.h) continue;
        for (int x = 0; x < s.w; ++x) {
            const int dx = s.hotspot_x + x;
            if (dx < 0 || dx >= dst.w) continue;
            const Rgba c = s.pixels[static_cast<std::size_t>(y) * s.w + x];
            if (c.a == 0) continue;
            dst.pixels[static_cast<std::size_t>(dy) * dst.w + dx] = c;
        }
    }
}

Sprite HeadsCatalog::compose(const Appearance& a, int cell_size,
                             bool photo) const {
    Sprite out;
    if (a.head >= heads_.size()) return out;
    const HeadsHead& head = heads_[a.head];
    if (head.wardrobe >= wardrobes_.size() || head.base_frame.size() < 6)
        return out;
    const HeadsWardrobe& wr = wardrobes_[head.wardrobe];
    if (wr.classes.empty()) return out;
    const auto& cand =
        wr.classes[static_cast<std::size_t>(a.outfit_class) % wr.classes.size()];
    if (cand.empty()) return out;

    // srand(person id) — rolls are deterministic per person (0x53D690 L82).
    goc::core::Msvc1998Rng rng(a.seed);
    const std::uint32_t asm_id = cand[rng.next_u32() % cand.size()];
    if (asm_id >= assemblies_.size()) return out;
    const HeadsAssembly& asmb = assemblies_[asm_id];

    // Variant rolls: one per under slot; over-layer picks copy them.
    std::vector<std::uint32_t> var_a(asmb.frame_a.size(), 0);
    for (std::size_t i = 0; i < asmb.frame_a.size(); ++i) {
        const std::size_t len = asmb.frame_a[i].size();
        var_a[i] = len ? rng.next_u32() % len : 0;
    }

    out.w = cell_size;
    out.h = cell_size;
    out.pixels.assign(static_cast<std::size_t>(cell_size) * cell_size,
                      Rgba{0, 0, 0, 0});

    const auto file_of = [&](std::uint32_t idx) -> std::string {
        return idx < files_.size() ? files_[idx] : std::string();
    };
    const auto vcap = [&](std::uint32_t v, std::size_t slot) {
        const std::uint32_t fc = feat(a.head, slot);
        return fc ? v % fc : 0;
    };

    // The photo style (0x53E090) composes the 8-bit surface: the
    // index-100 COLORFILL (L182-186), the under layers, the head base +
    // hair / eyes / nose / mouth, the over layers (the same pass order as
    // below), then 0x5D0C30 (L278) remaps the WHOLE surface through
    // byte_7A4D78 and game.pal resolves it (an opaque 64/80 px photo).
    if (photo) {
        const std::size_t n = static_cast<std::size_t>(cell_size) * cell_size;
        std::vector<std::uint8_t> idx(n, 100);
        for (std::size_t i = 0; i < asmb.frame_a.size(); ++i) {
            if (asmb.frame_a[i].empty()) continue;
            blit_index(idx, cell_size, file_of(asmb.file_a[i][var_a[i]]),
                       asmb.frame_a[i][var_a[i]]);
        }
        blit_index(idx, cell_size, head.faces_file, head.base_frame[1]);
        blit_index(idx, cell_size, head.faces_file,
                   head.base_frame[4] + vcap(a.hair, 4));
        blit_index(idx, cell_size, head.faces_file,
                   head.base_frame[3] + vcap(a.eyes, 3));
        blit_index(idx, cell_size, head.faces_file,
                   head.base_frame[2] + vcap(a.nose, 2));
        blit_index(idx, cell_size, head.faces_file,
                   head.base_frame[5] + vcap(a.mouth, 5));
        for (std::size_t i = 0; i < asmb.frame_b.size(); ++i) {
            if (asmb.frame_b[i].empty()) continue;
            const std::uint32_t v =
                (i < var_a.size() ? var_a[i] : 0) %
                static_cast<std::uint32_t>(asmb.frame_b[i].size());
            blit_index(idx, cell_size, file_of(asmb.file_b[i][v]),
                       asmb.frame_b[i][v]);
        }
        for (std::size_t i = 0; i < n; ++i) {
            Rgba c = outfit_pal_[kPhotoRemap[idx[i]]];
            c.a = 255;
            out.pixels[i] = c;
        }
        return out;
    }
    // 1. backdrop (head bank).
    blit_part(out, head.faces_file, head.base_frame[0], false);
    // 2. under-layers (outfit banks)
    for (std::size_t i = 0; i < asmb.frame_a.size(); ++i) {
        if (asmb.frame_a[i].empty()) continue;
        blit_part(out, file_of(asmb.file_a[i][var_a[i]]),
                  asmb.frame_a[i][var_a[i]], true);
    }
    // 3. head base, hair, eyes, nose, mouth (variant adds to the base frame).
    blit_part(out, head.faces_file, head.base_frame[1], false);
    blit_part(out, head.faces_file, head.base_frame[4] + vcap(a.hair, 4), false);
    blit_part(out, head.faces_file, head.base_frame[3] + vcap(a.eyes, 3), false);
    blit_part(out, head.faces_file, head.base_frame[2] + vcap(a.nose, 2), false);
    blit_part(out, head.faces_file, head.base_frame[5] + vcap(a.mouth, 5), false);
    // 4. over-layers (variant pick copied from the under roll — L168-180).
    // Photo mode draws them too — the byte-verified 0x53E090 sequence keeps
    // every layer pass; retail's "hatless" property is DATA (the separate
    // Hatless catalog's assemblies), not a composer branch. The over list
    // also carries the suit/collar art (slot semantics are data, spec
    // A.8#5), so skipping it strips the suits — the un-RE'd hatless
    // assembly split stays a filed residue.
    for (std::size_t i = 0; i < asmb.frame_b.size(); ++i) {
        if (asmb.frame_b[i].empty()) continue;
        const std::uint32_t v =
            (i < var_a.size() ? var_a[i] : 0) %
            static_cast<std::uint32_t>(asmb.frame_b[i].size());
        blit_part(out, file_of(asmb.file_b[i][v]), asmb.frame_b[i][v], true);
    }
    return out;
}

}  // namespace goc::assets
