#include "game/ui/book/book_faces.h"

#include "core/sim/world.h"

namespace goc::game::ui::book {

const assets::Sprite* cached_portrait(BookState& st, const AppAssets& a,
                                      std::uint32_t seed) {
    const bool hi = st.face_hi && a.heads_cat_hi;   // The rung's art
    const auto& heads_cat = hi ? a.heads_cat_hi : a.heads_cat;
    if (!heads_cat || heads_cat->heads().empty()) return nullptr;
    const std::uint32_t key = seed ^ (hi ? 0x80000000u : 0u);
    for (auto& [k, s] : st.faces)
        if (k == key) return s.w > 0 ? &s : nullptr;
    const auto& cats = heads_cat->categories();
    assets::Appearance ap;
    const std::uint32_t eth =
        cats.empty() ? 0 : seed % static_cast<std::uint32_t>(cats.size());
    if (!cats.empty() && !cats[eth].male_heads.empty())
        ap.head = cats[eth].male_heads[seed % cats[eth].male_heads.size()];
    else
        ap.head = seed % static_cast<std::uint32_t>(heads_cat->heads().size());
    ap.hair = seed / 7 % heads_cat->feat(ap.head, 4);
    ap.eyes = seed / 3 % heads_cat->feat(ap.head, 3);
    ap.mouth = seed / 5 % heads_cat->feat(ap.head, 5);
    ap.outfit_class = 6;
    ap.seed = seed;
    st.faces.emplace_back(key, heads_cat->compose(ap, hi ? 80 : 64));
    if (st.faces.size() > 24) st.faces.erase(st.faces.begin());
    const assets::Sprite& s = st.faces.back().second;
    return s.w > 0 ? &s : nullptr;
}

int person_outfit_class(std::uint8_t kind, std::uint32_t id) {
    // 0x53D690's switch on +0x0A.
    switch (kind) {
        case 0x0F: return 6;   // econ +65 for a type-3 home: not modelled
        case 0x10: case 0x24: return 6;
        case 0x11: case 0x12: case 0x21: return 4;
        case 0x13: case 0x14: case 0x22: return 9;
        case 0x15: case 0x16: case 0x1A: case 0x1B: case 0x1E: case 0x20:
            return 3;
        case 0x18: return 8;
        case 0x19: case 0x23: return 10;
        case 0x1C: case 0x1D: return (id & 1u) ? 1 : 2;   // +0x84 bit 22 -> 3
        case 0x1F: return 0;
        default: return 6;
    }
}

assets::Appearance person_appearance(const assets::HeadsCatalog& cat,
                                     const core::Entity& e,
                                     std::uint32_t seed_bias) {
    assets::Appearance ap;
    const std::uint32_t nheads = static_cast<std::uint32_t>(cat.heads().size());
    if (e.face_bits != 0 && (e.face_bits & 0x3Fu) < nheads) {
        // +0x24: bits 0-5 head, 6-7 hair, 8-10 eyes, 11 nose, 12-14 mouth.
        ap.head = e.face_bits & 0x3Fu;
        ap.hair = (e.face_bits >> 6) & 3u;
        ap.eyes = (e.face_bits >> 8) & 7u;
        ap.nose = (e.face_bits >> 11) & 1u;
        ap.mouth = (e.face_bits >> 12) & 7u;
    } else if (nheads > 0) {
        // No +0x24 carried: the synthetic id-derived parts (the pre-
        // rule, seed id+1).
        const std::uint32_t seed = e.id + 1;
        const auto& cats = cat.categories();
        const std::uint32_t eth =
            cats.empty() ? 0 : seed % static_cast<std::uint32_t>(cats.size());
        if (!cats.empty() && !cats[eth].male_heads.empty())
            ap.head = cats[eth].male_heads[seed % cats[eth].male_heads.size()];
        else
            ap.head = seed % nheads;
        ap.hair = seed / 7 % cat.feat(ap.head, 4);
        ap.eyes = seed / 3 % cat.feat(ap.head, 3);
        ap.mouth = seed / 5 % cat.feat(ap.head, 5);
    }
    ap.outfit_class = person_outfit_class(e.raw_tag, e.id);
    ap.seed = e.id + seed_bias;   // srand(+0x40 + map+0x16E0)
    return ap;
}

const assets::Sprite* person_portrait(BookState& st, const AppAssets& a,
                                      const core::Entity& e,
                                      std::uint32_t seed_bias) {
    // The active rung's art at its own cell (0x53D690: 64 / 80 px).
    const bool hi = st.face_hi && a.heads_cat_hi;
    const auto& heads_cat = hi ? a.heads_cat_hi : a.heads_cat;
    if (!heads_cat || heads_cat->heads().empty()) return nullptr;
    const std::uint32_t key = (e.id + 1) | (hi ? 0x80000000u : 0u);
    for (auto& [k, s] : st.faces)
        if (k == key) return s.w > 0 ? &s : nullptr;
    st.faces.emplace_back(
        key, heads_cat->compose(person_appearance(*heads_cat, e, seed_bias),
                                hi ? 80 : 64));
    if (st.faces.size() > 24) st.faces.erase(st.faces.begin());
    const assets::Sprite& s = st.faces.back().second;
    return s.w > 0 ? &s : nullptr;
}

std::uint32_t face_seed_bias(const core::World& w) {
    return w.grid() ? w.grid()->appearance_seed() : 0u;
}

std::uint32_t name_seed(const std::string& n) {
    std::uint32_t h = 2166136261u;
    for (char c : n) h = (h ^ static_cast<unsigned char>(c)) * 16777619u;
    return h | 1u;
}

}  // namespace goc::game::ui::book
