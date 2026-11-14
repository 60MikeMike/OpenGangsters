#include "data/xtx/scenario_manifest.h"

#include <cctype>
#include <fstream>
#include <iterator>

#include "data/xtx/xtx.h"

namespace goc::data {
namespace {

std::string lower(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

// Whitespace token stream with '#'-to-EOL comments (sub_701910 reader).
std::vector<std::string> tokenize(const std::string& text) {
    std::vector<std::string> out;
    std::string cur;
    bool comment = false;
    for (char c : text) {
        if (c == '\n') comment = false;
        if (comment) continue;
        if (c == '#') {
            comment = true;
            if (!cur.empty()) { out.push_back(cur); cur.clear(); }
            continue;
        }
        if (std::isspace(static_cast<unsigned char>(c))) {
            if (!cur.empty()) { out.push_back(cur); cur.clear(); }
        } else {
            cur += c;
        }
    }
    if (!cur.empty()) out.push_back(cur);
    return out;
}

}  // namespace

std::optional<ScenarioManifest> ScenarioManifest::parse(const std::string& text) {
    const std::vector<std::string> tok = tokenize(text);
    std::size_t i = 0;
    if (i >= tok.size()) return std::nullopt;
    const int count = std::atoi(tok[i++].c_str());
    if (count <= 0 || count > 1000) return std::nullopt;

    ScenarioManifest m;
    for (int e = 0; e < count && i < tok.size(); ++e) {
        // Name = first token + any tokens before the '['-opening one (the engine
        // stores only the first word; the menu recovers the rest — spec §5).
        std::string display = tok[i++];
        std::vector<std::string> parts;
        while (i < tok.size() && tok[i].find('[') != 0 && tok[i].find(']') == std::string::npos) {
            display += " " + tok[i++];
        }
        // Bracket block: accumulate until a token containing ']'.
        while (i < tok.size()) {
            const std::string& t = tok[i++];
            parts.push_back(t);
            if (t.find(']') != std::string::npos) break;
        }
        // Engine-exact description join (0x647C20 L107-146).
        std::string desc;
        for (const std::string& p : parts) {
            std::string q = (!p.empty() && p[0] == '[') ? p.substr(1) : p;
            if (!q.empty() && q.back() == ']') {
                desc += q.substr(0, q.size() - 1);
            } else {
                desc += q + " ";
            }
        }
        for (char& c : desc)
            if (c == '~') c = '\n';
        if (i >= tok.size()) break;
        ScenarioEntry entry;
        entry.display = display;
        entry.description = desc;
        entry.dat_file = tok[i++];
        m.entries_.push_back(std::move(entry));
    }
    if (m.entries_.empty()) return std::nullopt;
    return m;
}

std::optional<ScenarioManifest> ScenarioManifest::load(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return std::nullopt;
    std::vector<std::uint8_t> raw{std::istreambuf_iterator<char>(f),
                                  std::istreambuf_iterator<char>()};
    if (raw.empty()) return std::nullopt;
    std::vector<std::uint8_t> dec = xtx_decode(raw);
    return parse(std::string(dec.begin(), dec.end()));
}

const ScenarioEntry* ScenarioManifest::by_stem(const std::string& stem) const {
    const std::string want = lower(stem) + ".dat";
    for (const ScenarioEntry& e : entries_)
        if (lower(e.dat_file) == want) return &e;
    return nullptr;
}

namespace {

// Retail string-token read (0x701B70 semantics): skip
// whitespace + '#'-to-EOL comment lines, then copy until TAB/CR/LF —
// interior spaces survive ("Tutorials\BMP\00000 Logo.bmp"). Returns
// nullopt at end of stream.
std::optional<std::string> next_line_token(const std::string& text,
                                           std::size_t& i) {
    for (;;) {
        while (i < text.size() &&
               std::isspace(static_cast<unsigned char>(text[i])))
            ++i;
        if (i < text.size() && text[i] == '#') {
            while (i < text.size() && text[i] != '\n') ++i;
            continue;
        }
        break;
    }
    if (i >= text.size()) return std::nullopt;
    const std::size_t start = i;
    while (i < text.size() && text[i] != '\t' && text[i] != '\r' &&
           text[i] != '\n')
        ++i;
    std::size_t end = i;
    while (end > start &&
           std::isspace(static_cast<unsigned char>(text[end - 1])))
        --end;
    return text.substr(start, end - start);
}

}  // namespace

std::optional<TutorialPageList> TutorialPageList::parse(const std::string& text) {
    std::size_t i = 0;
    const auto count_tok = next_line_token(text, i);
    if (!count_tok) return std::nullopt;
    const int count = std::atoi(count_tok->c_str());
    if (count <= 0 || count > 1000) return std::nullopt;
    TutorialPageList l;
    for (int p = 0; p < count; ++p) {
        auto bmp = next_line_token(text, i);
        if (!bmp) break;
        auto wav = next_line_token(text, i);
        if (!wav) break;
        l.pages_.push_back(TutorialPage{std::move(*bmp), std::move(*wav)});
    }
    if (l.pages_.empty()) return std::nullopt;
    return l;
}

std::optional<TutorialPageList> TutorialPageList::load(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return std::nullopt;
    std::vector<std::uint8_t> raw{std::istreambuf_iterator<char>(f),
                                  std::istreambuf_iterator<char>()};
    if (raw.empty()) return std::nullopt;
    std::vector<std::uint8_t> dec = xtx_decode(raw);
    return parse(std::string(dec.begin(), dec.end()));
}

}  // namespace goc::data
