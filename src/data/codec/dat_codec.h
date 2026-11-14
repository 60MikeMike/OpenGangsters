// Scenario/save .dat container codec (Huffman + RLE) and section splitter.
//
// Faithful C++ port of, which is itself a port
// of the original engine's decompressor (sub_42C8F0 -> tree parse sub_6CA7F0 ->
// Huffman sub_42CBD0 -> RLE sub_42D2C0). The Python file remains the byte-exact
// oracle: tests/ assert this port matches it on all stock scenes.
//
// Format (, 2B/5.2):
//   - Huffman tree: a symbol byte on EVERY node; child markers 0x4C='L'/0x52='R'.
//   - Huffman bitstream: MSB-first, bit set => right. Stops on input exhaustion.
//   - RLE (PackBits-like): length byte; 0..127 => that many literal bytes follow;
//     0x80..0xFF => repeat the next byte (256-len) times. Stops on input exhaustion.
//   - Decompressed: u32 sectionCount, then per section {u8 id, u32 unk, u32 len,
//     u8 data[len]}. Section 2 is the city map (u32 fields; +0x08=W, +0x0C=H).
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace goc::data {

using Bytes = std::vector<std::uint8_t>;

// One parsed container section.
struct Section {
    std::uint8_t id = 0;
    std::uint32_t unknown = 0;  // second header dword (0 in stock files)
    Bytes data;
};

// Decompress a raw .dat (Huffman then RLE). Throws std::runtime_error on a
// malformed Huffman tree (bad direction marker, a node with only one child,
// a lone leaf, a truncated or over-deep tree) and on output past 256 MB.
Bytes decompress(const Bytes& raw);

// Recompress: reuse the original file's Huffman tree verbatim, RLE- then
// Huffman-encode `decompressed`. Byte-compatible with the game's decompressor
// (proven in-game via the M1a identity test). `original_raw` supplies the tree.
Bytes recompress(const Bytes& decompressed, const Bytes& original_raw);

// Split a decompressed buffer into sections. Returns the declared section count
// (may exceed sections.size() if the buffer is truncated).
std::uint32_t parse_sections(const Bytes& decompressed, std::vector<Section>& out);

// Low-level pieces, exposed for tests / reuse.
Bytes rle_decode(const Bytes& data);
Bytes rle_encode(const Bytes& data);

}  // namespace goc::data
