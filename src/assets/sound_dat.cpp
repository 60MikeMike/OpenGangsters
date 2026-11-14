#include "assets/sound_dat.h"

#include <cstring>
#include <fstream>
#include <iterator>

namespace goc::assets {
namespace {
std::uint32_t u32(const std::vector<std::uint8_t>& b, std::size_t off) {
    std::uint32_t v = 0;
    if (off + 4 <= b.size()) std::memcpy(&v, b.data() + off, 4);
    return v;
}
std::int32_t i32(const std::vector<std::uint8_t>& b, std::size_t off) {
    return static_cast<std::int32_t>(u32(b, off));
}
std::vector<std::uint8_t> read_all(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return {};
    return std::vector<std::uint8_t>((std::istreambuf_iterator<char>(f)),
                                     std::istreambuf_iterator<char>());
}
}  // namespace

std::optional<SoundDat> SoundDat::parse(const std::vector<std::uint8_t>& b) {
    if (b.size() < 0x34) return std::nullopt;
    const std::uint32_t n_clips = u32(b, 0x20);
    const std::uint32_t n_pos = u32(b, 0x30);
    if (n_clips == 0 || n_clips > 4096 || n_pos > 4096) return std::nullopt;

    const std::size_t base = 0x34;
    const std::size_t pos_base = base + 36ull * n_clips;
    const std::size_t data_start = pos_base + 60ull * n_pos;
    if (data_start > b.size()) return std::nullopt;

    SoundDat out;
    // Positional config fields +3/+4 carry the sample rate (0x5622 = 22050).
    if (n_pos > 0) {
        const std::uint32_t r = u32(b, pos_base + 12);
        if (r >= 8000 && r <= 48000) out.rate_ = static_cast<int>(r);
    }

    out.clips_.reserve(n_clips);
    std::uint64_t total_pcm = 0;
    for (std::uint32_t i = 0; i < n_clips; ++i) {
        const std::size_t rec = base + 36ull * i;
        const std::uint32_t off = u32(b, rec + 0);
        const std::uint32_t len = u32(b, rec + 4);
        if (static_cast<std::uint64_t>(off) + len > b.size()) return std::nullopt;
        // sweep: the stock clips tile the file exactly, so
        // the lengths can never sum past EOF; a corrupt table claiming
        // overlapping full-file runs would otherwise decode count x file-size
        // bytes of PCM (4096 records x 4 MB = a 16 GB allocation).
        total_pcm += len;
        if (total_pcm > b.size()) return std::nullopt;
        SoundClip c;
        c.index = u32(b, rec + 8);
        c.flags = u32(b, rec + 12);
        c.base_vol = i32(b, rec + 16);
        c.max_dist = i32(b, rec + 20);
        c.min_dist = i32(b, rec + 24);
        c.doppler = i32(b, rec + 28);
        c.period = i32(b, rec + 32);
        const std::size_t samples = len / 2;
        c.pcm.resize(samples);
        if (samples) std::memcpy(c.pcm.data(), b.data() + off, samples * 2);
        out.clips_.push_back(std::move(c));
    }
    out.ambients_.reserve(n_pos);
    for (std::uint32_t i = 0; i < n_pos; ++i) {
        const std::size_t rec = pos_base + 60ull * i;
        AmbientDef a;
        for (std::size_t f = 0; f < a.raw.size(); ++f)
            a.raw[f] = i32(b, rec + f * 4);
        out.ambients_.push_back(a);
    }
    return out;
}

std::optional<SoundDat> SoundDat::load(const std::string& path) {
    std::vector<std::uint8_t> bytes = read_all(path);
    if (bytes.empty()) return std::nullopt;
    return parse(bytes);
}

}  // namespace goc::assets
