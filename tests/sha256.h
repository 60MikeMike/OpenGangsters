// Minimal SHA-256 (public-domain style) for byte-exact golden comparison in tests.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace goctest {
std::string sha256_hex(const std::vector<std::uint8_t>& data);
}
