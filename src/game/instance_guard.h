// the single-instance key: the working directory hashed case-blind
// (FNV-1a, ASCII a-z folded to A-Z) - the scope of the shared saves\ slots
// and settings.ini. main() names its guard mutex from it.
//
// `got` is GetCurrentDirectoryA's return - the path's length when
// it fits the buffer, the size the path NEEDS (larger than `cap`) when it
// does not, 0 on failure. Only a path that fits is in the buffer: anything
// else hashes as the empty path instead of reading past it.
#pragma once

#include <cstddef>

namespace goc::game {

inline unsigned long long instance_dir_key(const char* buf, std::size_t cap,
                                           std::size_t got) {
    unsigned long long h = 1469598103934665603ull;
    if (buf == nullptr || got >= cap) return h;
    for (std::size_t i = 0; i < got; ++i) {
        unsigned char c = static_cast<unsigned char>(buf[i]);
        if (c >= 'a' && c <= 'z') c = static_cast<unsigned char>(c - 32);
        h ^= c;
        h *= 1099511628211ull;
    }
    return h;
}

}  // namespace goc::game
