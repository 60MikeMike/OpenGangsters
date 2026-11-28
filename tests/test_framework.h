// Tiny zero-dependency test harness (avoids pulling in GoogleTest for P0).
#pragma once

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>
#include <vector>

#if defined(_WIN32)
#include <process.h>
#else
#include <unistd.h>
#endif

namespace goctest {

struct Case {
    std::string name;
    void (*fn)();
};

std::vector<Case>& registry();
int& failures();
int& checks();

struct Registrar {
    Registrar(const char* name, void (*fn)()) { registry().push_back({name, fn}); }
};

inline void expect(bool cond, const char* expr, const char* file, int line) {
    ++checks();
    if (!cond) {
        ++failures();
        std::printf("  FAIL %s:%d  EXPECT(%s)\n", file, line, expr);
    }
}

// Per-run TEMP fixture path (residuals-ledger item 10, the v0.13.64
// cross-process flake): every fixed goc_* TEMP fixture name gets the
// process id suffixed — `goc_<name>.<pid>.gocsave` — so two concurrent
// suite runs can never read each other's half-written fixtures. Callers
// pass the bare stem ("goc_savestate_test"); the helper owns the
// `<stem>.<pid>.gocsave` shape. `temp_fixture_dir` is the directory twin
// (no extension) for fixtures that are directories, not files.
inline std::string temp_fixture(const std::string& stem) {
#if defined(_WIN32)
    const int pid = _getpid();
#else
    const int pid = static_cast<int>(getpid());
#endif
    return (std::filesystem::temp_directory_path() /
            (stem + "." + std::to_string(pid) + ".gocsave"))
        .string();
}

inline std::filesystem::path temp_fixture_dir(const std::string& stem) {
#if defined(_WIN32)
    const int pid = _getpid();
#else
    const int pid = static_cast<int>(getpid());
#endif
    return std::filesystem::temp_directory_path() /
           (stem + "." + std::to_string(pid));
}

// Downgrade an in-memory GOCS image to a legacy version stamp (the ladder
// tests' shared byte surgery — one definition so every TU excises the same
// fields). The v24 writer carries the generation identity ({u8 len; chars;
// u8 garage[4]}) in the header after ticksPerWeek; pre-v24 dialects don't,
// so a downgrade excises it. Targets < 14 also excise the u32 body checksum
// at bytes 8..11 (that field is v14+); targets >= 14 get the checksum
// recomputed over the shifted body. Returns false on malformed images.
// The v62 writer adds nine bytes after the v24 block (the session
// knobs and the generator's inputs: u16, u8, u8, i32, u8); a downgrade below
// 62 excises them the same way.
template <typename ByteVec>
inline bool downgrade_gocs_image(ByteVec& bytes, std::uint32_t version) {
    if (bytes.size() < 12) return false;
    std::uint32_t cur = 0;
    std::memcpy(&cur, bytes.data() + 4, 4);
    if (cur >= 88 && version < 88) {
        // G2B (GOCS v88): the human command's blob identity after the v62 block
        // ({u8 len, chars} x 3, u8 female, u8 ethnic).
        const std::size_t slen = static_cast<unsigned char>(bytes[12]);
        const std::size_t ofs = 12 + 1 + slen + 4 + 8 + 1 + 20;
        if (bytes.size() < ofs + 5) return false;
        const std::size_t ilen = static_cast<unsigned char>(bytes[ofs]);
        const std::size_t at = ofs + 1 + ilen + 4 + 9;
        std::size_t end = at;
        for (int k = 0; k < 3; ++k) {
            if (bytes.size() < end + 1) return false;
            end += 1 + static_cast<unsigned char>(bytes[end]);
        }
        end += 2;
        if (bytes.size() < end) return false;
        bytes.erase(bytes.begin() + static_cast<std::ptrdiff_t>(at),
                    bytes.begin() + static_cast<std::ptrdiff_t>(end));
    }
    if (cur >= 62 && version < 62) {
        // The same walk as the v24 arm below, to the end of its block.
        const std::size_t slen = static_cast<unsigned char>(bytes[12]);
        const std::size_t ofs = 12 + 1 + slen + 4 + 8 + 1 + 20;
        if (bytes.size() < ofs + 5) return false;
        const std::size_t ilen = static_cast<unsigned char>(bytes[ofs]);
        const std::size_t at = ofs + 1 + ilen + 4;
        if (bytes.size() < at + 9) return false;
        bytes.erase(bytes.begin() + static_cast<std::ptrdiff_t>(at),
                    bytes.begin() + static_cast<std::ptrdiff_t>(at + 9));
    }
    if (cur >= 24 && version < 24) {
        // magic 4 + version 4 + checksum 4 + sceneLen 1 + scene + week 4 +
        // ticks 8 + outcome 1 + {gridW,gridH,cells,progress,tpw} 20.
        const std::size_t slen =
            static_cast<unsigned char>(bytes[12]);
        const std::size_t ofs = 12 + 1 + slen + 4 + 8 + 1 + 20;
        if (bytes.size() < ofs + 5) return false;
        const std::size_t ilen =
            static_cast<unsigned char>(bytes[ofs]);
        if (bytes.size() < ofs + 1 + ilen + 4) return false;
        bytes.erase(bytes.begin() + static_cast<std::ptrdiff_t>(ofs),
                    bytes.begin() +
                        static_cast<std::ptrdiff_t>(ofs + 1 + ilen + 4));
    }
    std::memcpy(bytes.data() + 4, &version, 4);
    if (version < 14) {
        bytes.erase(bytes.begin() + 8, bytes.begin() + 12);
    } else {
        std::uint32_t h = 2166136261u;
        for (std::size_t i = 12; i < bytes.size(); ++i) {
            h ^= static_cast<std::uint8_t>(bytes[i]);
            h *= 16777619u;
        }
        std::memcpy(bytes.data() + 8, &h, 4);
    }
    return true;
}

}  // namespace goctest

#define GOC_TEST(name)                                                        \
    static void name();                                                       \
    static ::goctest::Registrar goc_reg_##name(#name, &name);                 \
    static void name()

#define EXPECT(cond) ::goctest::expect((cond), #cond, __FILE__, __LINE__)
#define EXPECT_EQ(a, b) ::goctest::expect((a) == (b), #a " == " #b, __FILE__, __LINE__)
