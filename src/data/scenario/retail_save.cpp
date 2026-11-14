#include "data/scenario/retail_save.h"

#include <cstring>
#include <exception>

#include "data/scenario/scenario_load.h"
#include "data/scenario/section15.h"

namespace goc::data {

RetailSaveInfo peek_retail_save(const std::vector<Section>& sections) {
    RetailSaveInfo out;
    const Section* s24 = nullptr;
    const Section* s2 = nullptr;
    for (const auto& s : sections) {
        if (s.id == 24) s24 = &s;
        if (s.id == 2) s2 = &s;
    }
    if (!s2 || s2->data.size() < 86) return out;   // header + counter pairs

    // Section 24 — the container's only version stamp.
    if (s24 && s24->data.size() >= 4) {
        std::uint32_t len;
        std::memcpy(&len, s24->data.data(), 4);
        // Compared without adding to `len`. `4 + len` is 32-bit
        // and wrapped for len >= 0xFFFFFFFC, which let the scan below run
        // past the section.
        if (len > 0 && len <= s24->data.size() - 4) {
            const char* t = reinterpret_cast<const char*>(s24->data.data() + 4);
            std::size_t z = 0;
            while (z < len && t[z] != '\0') ++z;
            out.version.assign(t, z);
        }
    }
    out.retail_build = out.version.find("b2r291098") != std::string::npos;
    out.save_dialect = detect_save_dialect(sections, out.retail_build);

    // Section 2 header: +0 seed, +8 W, +12 H, +42 week (city[2405]).
    const auto u32at = [&](std::size_t off) {
        std::uint32_t v;
        std::memcpy(&v, s2->data.data() + off, 4);
        return v;
    };
    out.rng_seed = u32at(0);
    out.width = u32at(8);
    out.height = u32at(12);
    out.week = u32at(42);

    // Sections 6-9: the exact gang walk (cursor-proven; carries the
    // runtime overlay fields + the human gang's identity for the label).
    GangSections gs = parse_gang_sections(sections, out.save_dialect);
    if (!gs.ok) return out;
    out.human_gang = gs.human < 4 ? gs.human : 0;
    const GangDetail& hg = gs.gangs[static_cast<std::size_t>(out.human_gang)];
    out.gang_name = !hg.display_name.empty()
                        ? hg.display_name
                        : (hg.boss_last.empty()
                               ? hg.boss_first
                               : hg.boss_first + " " + hg.boss_last);
    out.gang_cash = hg.cash;
    out.members = hg.member_count;
    for (int g = 0; g < 4; ++g)
        if (gs.gangs[static_cast<std::size_t>(g)].is_mayor != 0) {
            out.mayor_gang = g;
            break;
        }
    out.ok = true;
    return out;
}

RetailSaveInfo peek_retail_save_file(
    const std::vector<std::uint8_t>& compressed) {
    try {   // decompress/split throw on corrupt containers (size caps)
        Bytes decomp = decompress(compressed);
        std::vector<Section> secs;
        parse_sections(decomp, secs);
        return peek_retail_save(secs);
    } catch (const std::exception&) {
        return RetailSaveInfo{};
    }
}

}  // namespace goc::data
