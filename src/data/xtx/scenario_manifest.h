// Scenario menu manifests:
// Data/Scenario.xtx, ScenarioMultiplayer.xtx, Tutorial.xtx — XOR-obfuscated
// text parsed by ScenarioList_LoadScenarioTxt (0x647C20): `count`, then per
// entry {name token(s), [description...] bracket block, dat-file token}.
// City display names ("GOLD RUSH") live ONLY here, not in the .dat files.
#pragma once

#include <optional>
#include <string>
#include <vector>

namespace goc::data {

struct ScenarioEntry {
    std::string display;      // full name (name token + words before the bracket)
    std::string description;  // bracket text; '~' already converted to '\n'
    std::string dat_file;     // e.g. "Scene2.dat"
};

class ScenarioManifest {
public:
    static std::optional<ScenarioManifest> parse(const std::string& text);
    // Loads + XTX-decodes a manifest file.
    static std::optional<ScenarioManifest> load(const std::string& path);

    const std::vector<ScenarioEntry>& entries() const { return entries_; }
    // Display name for a scenario file stem ("Scene2" -> "GOLD RUSH");
    // nullptr when the stem is not in the manifest. Case-insensitive.
    const ScenarioEntry* by_stem(const std::string& stem) const;

private:
    std::vector<ScenarioEntry> entries_;
};

// Tutorial briefing page list: Tutorials/Tutorial%i.xtx (loader 0x64A0E0,)
// : `u32 pageCount` then per page two
// string tokens {backdrop BMP path, narration WAV path}. The retail token
// reader (0x701B70 per §0.2) runs to TAB/CR/LF — spaces stay INSIDE the
// token ("Tutorials\BMP\00000 Logo.bmp"), so this parser is line-token
// based, unlike the whitespace-token manifest above.
struct TutorialPage {
    std::string bmp;   // e.g. "Tutorials\BMP\00000 Logo.bmp"
    std::string wav;   // e.g. "Tutorials\WAV\00000.wav"
};

class TutorialPageList {
public:
    static std::optional<TutorialPageList> parse(const std::string& text);
    // Loads + XTX-decodes a page-list file.
    static std::optional<TutorialPageList> load(const std::string& path);

    const std::vector<TutorialPage>& pages() const { return pages_; }

private:
    std::vector<TutorialPage> pages_;
};

}  // namespace goc::data
