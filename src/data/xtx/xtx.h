// XTX text-config codec. Data\*.xtx are XOR-obfuscated ASCII:
//   full DWORDs XOR 0xFADEDEAF (LE: AF DE DE FA by byte position mod 4);
//   the trailing 1-3 bytes (past the last full dword) are bitwise-NOT.
// The transform is its own inverse (decode == encode). Port of
#pragma once

#include <cstdint>
#include <vector>

namespace goc::data {

// Apply the XTX transform in place-equivalent (returns a new buffer).
std::vector<std::uint8_t> xtx_transform(const std::vector<std::uint8_t>& data);

inline std::vector<std::uint8_t> xtx_decode(const std::vector<std::uint8_t>& d) {
    return xtx_transform(d);
}
inline std::vector<std::uint8_t> xtx_encode(const std::vector<std::uint8_t>& d) {
    return xtx_transform(d);
}

}  // namespace goc::data
