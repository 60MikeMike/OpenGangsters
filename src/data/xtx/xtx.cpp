#include "data/xtx/xtx.h"

namespace goc::data {

std::vector<std::uint8_t> xtx_transform(const std::vector<std::uint8_t>& data) {
    static constexpr std::uint8_t kKey[4] = {0xAF, 0xDE, 0xDE, 0xFA};  // 0xFADEDEAF LE
    const std::size_t n = data.size();
    const std::size_t full = (n / 4) * 4;
    std::vector<std::uint8_t> out(n);
    for (std::size_t i = 0; i < full; ++i) {
        out[i] = static_cast<std::uint8_t>(data[i] ^ kKey[i & 3]);
    }
    for (std::size_t i = full; i < n; ++i) {
        out[i] = static_cast<std::uint8_t>(~data[i]);
    }
    return out;
}

}  // namespace goc::data
