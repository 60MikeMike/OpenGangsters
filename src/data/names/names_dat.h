// Data\Names\Names.dat — the original name pools (loader 0x58DB50; format
// verified cursor-exact in). The one
// Huffman+RLE-compressed Data file (same codec as the scenario containers):
//   u32 groupCount (15 ethnic groups 0..14)
//   per group: u32 nMale;   nMale   x char[32] (NUL-padded cells)
//              u32 nFemale; nFemale x char[32]
//              u32 nSurname;nSurname x char[32]
//   u32 nickCount (216); nickCount x char[32]
// Group 14 is the predefined-hood special pair; groups 8..13 are the big
// generic pools. Consumers: person factories' name rolls, the cell-info
// owner display (deterministic per-cell pick).
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "data/codec/dat_codec.h"

namespace goc::data {

struct NameGroup {
    std::vector<std::string> male;
    std::vector<std::string> female;
    std::vector<std::string> surname;
};

class NamesDat {
public:
    // Parse an already-DECOMPRESSED Names.dat payload (cursor-exact walk;
    // nullopt when the walk overruns).
    static std::optional<NamesDat> parse(const Bytes& decompressed);
    // Load + decompress Data\Names\Names.dat.
    static std::optional<NamesDat> load(const std::string& path);

    const std::vector<NameGroup>& groups() const { return groups_; }
    const std::vector<std::string>& nicknames() const { return nicks_; }

    // Deterministic "Fore Surname" pick — the owner-display roll. The seed
    // fans out over group (the 8 general pools 0..7 by default), forename
    // and surname; the same seed always yields the same name.
    std::string pick_full_name(std::uint32_t seed, bool female = false) const;
    // Deterministic nickname off the SAME seed (an independent hash lane —
    // pick_full_name's forename/surname stay identical): the retail person
    // identity is a first/`nick'/last TRIPLE (0x5FF5E0 name rows; the
    // Names.dat nickname pool is the authored source). W-B: the
    // person card's three name rows.
    std::string pick_nickname(std::uint32_t seed) const;

private:
    std::vector<NameGroup> groups_;
    std::vector<std::string> nicks_;
};

}  // namespace goc::data
