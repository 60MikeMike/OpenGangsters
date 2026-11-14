#include "data/xtx/constants.h"

#include <cctype>
#include <fstream>
#include <iterator>

#include "data/xtx/xtx.h"

namespace goc::data {

// The original loader does 138 sequential Int_ReadToken calls over the shared
// tokenizer (whitespace-separated, '#' comments to EOL) — parse the same way.
std::optional<GameConstants> GameConstants::parse(const std::string& text) {
    GameConstants out;
    out.values_.reserve(kCount);
    std::size_t i = 0;
    while (i < text.size() && out.values_.size() < kCount) {
        const char c = text[i];
        if (c == '#') {                       // comment to end of line
            while (i < text.size() && text[i] != '\n') ++i;
            continue;
        }
        if (std::isspace(static_cast<unsigned char>(c))) { ++i; continue; }
        const bool neg = c == '-';
        std::size_t j = i + (neg ? 1 : 0);
        if (j >= text.size() || !std::isdigit(static_cast<unsigned char>(text[j]))) {
            // Non-numeric junk token: skip it (the original's zero-first read
            // contract would leave 0; stock data never hits this).
            while (i < text.size() && !std::isspace(static_cast<unsigned char>(text[i])) &&
                   text[i] != '#')
                ++i;
            continue;
        }
        long v = 0;
        while (j < text.size() && std::isdigit(static_cast<unsigned char>(text[j]))) {
            v = v * 10 + (text[j] - '0');
            ++j;
        }
        out.values_.push_back(static_cast<std::int32_t>(neg ? -v : v));
        i = j;
    }
    if (out.values_.empty()) return std::nullopt;
    return out;
}

namespace {
// A modded Constants.txt may be plain text; the shipped Constants.xtx is
// XOR-obfuscated. Decode only when the head is not already printable ASCII.
bool looks_ascii(const std::vector<std::uint8_t>& b) {
    const std::size_t n = b.size() < 256 ? b.size() : 256;
    if (n == 0) return false;
    std::size_t printable = 0;
    for (std::size_t i = 0; i < n; ++i) {
        const std::uint8_t c = b[i];
        if ((c >= 0x20 && c < 0x7F) || c == '\r' || c == '\n' || c == '\t') ++printable;
    }
    return printable * 10 >= n * 9;
}
}  // namespace

std::optional<GameConstants> GameConstants::load_from_dir(const std::string& data_dir) {
    for (const char* name : {"/Constants.xtx", "/Constants.txt"}) {
        std::ifstream f(data_dir + name, std::ios::binary);
        if (!f) continue;
        std::vector<std::uint8_t> raw((std::istreambuf_iterator<char>(f)),
                                      std::istreambuf_iterator<char>());
        if (raw.empty()) continue;
        const std::vector<std::uint8_t> text = looks_ascii(raw) ? raw : xtx_decode(raw);
        if (auto parsed = parse(std::string(text.begin(), text.end()))) return parsed;
    }
    return std::nullopt;
}

}  // namespace goc::data
