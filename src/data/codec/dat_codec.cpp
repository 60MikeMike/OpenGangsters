#include "data/codec/dat_codec.h"

#include <array>
#include <cstring>
#include <stdexcept>

namespace goc::data {
namespace {

// Hard cap on decompressed output. Stock scenes/saves decompress to 1-4 MB;
// 256 MB rejects corrupt streams (e.g. a degenerate tree or runaway RLE)
// before they can OOM the process, without limiting any real map.
constexpr std::size_t kMaxDecompressed = 256u * 1024u * 1024u;
// A Huffman tree over 256 byte symbols can never be deeper than 255; a bigger
// depth means a corrupt/adversarial stream (and would risk stack overflow).
constexpr int kMaxTreeDepth = 300;

// Huffman tree as a flat node pool. A node is a leaf iff it has no children;
// only leaves carry a symbol. This mirrors
struct Node {
    int left = -1;
    int right = -1;
    int symbol = -1;  // 0..255, or -1 if this is an internal node
    bool has_children() const { return left != -1 || right != -1; }
};

struct Tree {
    std::vector<Node> nodes;  // nodes[0] is the root
    std::size_t consumed = 0;  // bytes of `raw` used by the tree
};

// Recursively parse the tree. Each node: u8 nchild; nchild x {u8 dir, subtree};
// then u8 symbol (kept only if this node is a leaf).
int build_node(const Bytes& data, std::size_t& pos, std::vector<Node>& nodes,
               int depth) {
    if (depth > kMaxTreeDepth) {
        throw std::runtime_error("dat_codec: Huffman tree too deep (corrupt)");
    }
    const int idx = static_cast<int>(nodes.size());
    nodes.emplace_back();

    if (pos >= data.size()) {
        throw std::runtime_error("dat_codec: truncated Huffman tree (nchild)");
    }
    const std::uint8_t nchild = data[pos++];
    for (std::uint8_t k = 0; k < nchild; ++k) {
        if (pos >= data.size()) {
            throw std::runtime_error("dat_codec: truncated Huffman tree (dir)");
        }
        const std::uint8_t direction = data[pos++];
        const int child = build_node(data, pos, nodes, depth + 1);
        if (direction == 0x4C) {          // 'L'
            nodes[static_cast<std::size_t>(idx)].left = child;
        } else if (direction == 0x52) {   // 'R'
            nodes[static_cast<std::size_t>(idx)].right = child;
        } else {
            throw std::runtime_error("dat_codec: bad tree direction marker");
        }
    }
    // A node with children needs both sides. The decoder steps
    // left or right on every bit and indexes the result, so a node with one
    // child (or two on the same side) sent it to nodes[-1]. Retail's reader
    // 0x6CA7F0 takes any child count and its decoder would follow the null
    // pointer; no shipped file has such a node, and this port refuses it.
    {
        const Node& self = nodes[static_cast<std::size_t>(idx)];
        if (self.has_children() && (self.left == -1 || self.right == -1)) {
            throw std::runtime_error(
                "dat_codec: Huffman node with one child (corrupt)");
        }
    }
    if (pos >= data.size()) {
        throw std::runtime_error("dat_codec: truncated Huffman tree (symbol)");
    }
    const std::uint8_t sym = data[pos++];
    if (!nodes[static_cast<std::size_t>(idx)].has_children()) {
        nodes[static_cast<std::size_t>(idx)].symbol = sym;
    }
    return idx;
}

Tree build_tree(const Bytes& raw) {
    Tree t;
    std::size_t pos = 0;
    build_node(raw, pos, t.nodes, 0);
    t.consumed = pos;
    // A childless root would emit its symbol forever without consuming a bit
    // (the decoder only advances on internal nodes) — reject it up front.
    if (!t.nodes.empty() && !t.nodes[0].has_children()) {
        throw std::runtime_error("dat_codec: degenerate lone-leaf Huffman tree");
    }
    return t;
}

// Faithful reproduction of the Python decoder's control flow, including the
// no-bit-advance step on a leaf and the byte-boundary leaf flush. Throws when
// the output exceeds kMaxDecompressed (a lone-leaf tree emits its symbol once
// per BIT, so a corrupt tree can blow the output up 8x+ per input byte).
Bytes huffman_decode(const Bytes& data, const Tree& tree, std::size_t start) {
    Bytes out;
    const std::vector<Node>& nodes = tree.nodes;
    int node = 0;  // root
    const std::size_t n = data.size();
    for (std::size_t i = start; i < n;) {
        const std::uint8_t b = data[i];
        ++i;
        std::uint8_t bit = 0x80;
        while (bit) {
            const Node& cur = nodes[static_cast<std::size_t>(node)];
            if (cur.has_children()) {
                node = (b & bit) ? cur.right : cur.left;
                bit >>= 1;
            } else if (cur.symbol != -1) {
                out.push_back(static_cast<std::uint8_t>(cur.symbol));
                node = 0;  // reset to root; do NOT advance the bit
            } else {
                bit >>= 1;
            }
        }
        const Node& cur = nodes[static_cast<std::size_t>(node)];
        if (!cur.has_children() && cur.symbol != -1) {
            out.push_back(static_cast<std::uint8_t>(cur.symbol));
            node = 0;
        }
        if (out.size() > kMaxDecompressed) {
            throw std::runtime_error(
                "dat_codec: Huffman output exceeds 256 MB (corrupt stream)");
        }
    }
    return out;
}

// Build per-symbol bit codes (left=0, right=1). A lone-leaf tree maps to "0".
void build_codes(const std::vector<Node>& nodes, int idx, std::string& code,
                 std::array<std::string, 256>& codes, std::array<bool, 256>& has) {
    if (idx < 0) return;
    const Node& node = nodes[static_cast<std::size_t>(idx)];
    if (!node.has_children() && node.symbol != -1) {
        codes[static_cast<std::size_t>(node.symbol)] = code.empty() ? "0" : code;
        has[static_cast<std::size_t>(node.symbol)] = true;
        return;
    }
    code.push_back('0');
    build_codes(nodes, node.left, code, codes, has);
    code.back() = '1';
    build_codes(nodes, node.right, code, codes, has);
    code.pop_back();
}

}  // namespace

Bytes rle_decode(const Bytes& data) {
    Bytes out;
    const std::size_t n = data.size();
    for (std::size_t i = 0; i < n;) {
        const std::uint8_t length = data[i++];
        if (length < 128) {  // literal run
            for (std::uint8_t k = 0; k < length && i < n; ++k) {
                out.push_back(data[i++]);
            }
        } else {             // repeat run
            const int rep = 256 - length;
            if (i < n) {
                const std::uint8_t v = data[i++];
                out.insert(out.end(), static_cast<std::size_t>(rep), v);
            }
        }
        if (out.size() > kMaxDecompressed) {
            throw std::runtime_error(
                "dat_codec: RLE output exceeds 256 MB (corrupt stream)");
        }
    }
    return out;
}

Bytes rle_encode(const Bytes& data) {
    Bytes out;
    const std::size_t n = data.size();
    constexpr std::size_t kMax = 126;
    for (std::size_t i = 0; i < n;) {
        std::size_t run = 1;
        while (i + run < n && data[i + run] == data[i] && run < kMax) {
            ++run;
        }
        if (run >= 2) {
            out.push_back(static_cast<std::uint8_t>((256 - run) & 0xFF));
            out.push_back(data[i]);
            i += run;
        } else {
            std::size_t j = i;
            Bytes lit;
            while (j < n && lit.size() < kMax) {
                if (j + 1 < n && data[j + 1] == data[j]) break;  // a run starts
                lit.push_back(data[j]);
                ++j;
            }
            out.push_back(static_cast<std::uint8_t>(lit.size()));
            out.insert(out.end(), lit.begin(), lit.end());
            i = j;
        }
    }
    return out;
}

Bytes decompress(const Bytes& raw) {
    const Tree tree = build_tree(raw);
    const Bytes huff = huffman_decode(raw, tree, tree.consumed);
    return rle_decode(huff);
}

Bytes recompress(const Bytes& decompressed, const Bytes& original_raw) {
    const Tree tree = build_tree(original_raw);

    std::array<std::string, 256> codes;
    std::array<bool, 256> has{};
    std::string scratch;
    build_codes(tree.nodes, 0, scratch, codes, has);

    const Bytes rle = rle_encode(decompressed);

    // Concatenate codes, pad to a byte boundary with '0', pack MSB-first.
    std::string bits;
    for (std::uint8_t sym : rle) {
        if (!has[sym]) {
            throw std::runtime_error("dat_codec: symbol missing from reused tree");
        }
        bits += codes[sym];
    }
    if (bits.size() % 8 != 0) {
        bits.append(8 - (bits.size() % 8), '0');
    }

    Bytes out(original_raw.begin(),
              original_raw.begin() + static_cast<std::ptrdiff_t>(tree.consumed));
    out.reserve(out.size() + bits.size() / 8);
    for (std::size_t k = 0; k < bits.size(); k += 8) {
        std::uint8_t byte = 0;
        for (int b = 0; b < 8; ++b) {
            byte = static_cast<std::uint8_t>((byte << 1) | (bits[k + static_cast<std::size_t>(b)] - '0'));
        }
        out.push_back(byte);
    }
    return out;
}

std::uint32_t parse_sections(const Bytes& d, std::vector<Section>& out) {
    out.clear();
    if (d.size() < 4) return 0;
    std::uint32_t count = 0;
    std::memcpy(&count, d.data(), 4);
    std::size_t pos = 4;
    for (std::uint32_t s = 0; s < count; ++s) {
        if (pos + 9 > d.size()) break;
        Section sec;
        sec.id = d[pos];
        std::memcpy(&sec.unknown, d.data() + pos + 1, 4);
        std::uint32_t length = 0;
        std::memcpy(&length, d.data() + pos + 5, 4);
        const std::size_t start = pos + 9;
        const std::size_t end = start + length;
        if (end > d.size()) {
            sec.data.assign(d.begin() + static_cast<std::ptrdiff_t>(start), d.end());
            out.push_back(std::move(sec));
            break;
        }
        sec.data.assign(d.begin() + static_cast<std::ptrdiff_t>(start),
                        d.begin() + static_cast<std::ptrdiff_t>(end));
        out.push_back(std::move(sec));
        pos = end;
    }
    return count;
}

}  // namespace goc::data
