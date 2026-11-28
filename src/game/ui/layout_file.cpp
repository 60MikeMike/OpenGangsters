// The layout file over the geometry tables, the book_layout.h
// berth tables and the label tables (layout_file.h).
#include "game/ui/layout_file.h"

#include <cctype>
#include <charconv>
#include <climits>
#include <deque>
#include <fstream>
#include <iterator>
#include <sstream>

#include "game/ui/book_layout.h"
#include "game/ui/book_tables.h"

namespace goc::game::ui {

namespace {

enum class Kind { Int, Short, Rect, Berth, Label };

struct Entry {
    const char* name;
    Kind kind;
    void* ptr;
    std::size_t elems;   // array length (1 for a scalar)
    std::size_t values() const {
        return (kind == Kind::Rect || kind == Kind::Berth) ? elems * 4 : elems;
    }
};

// A table's values as file tokens: decimal integers, or quoted labels.
using Tokens = std::vector<std::string>;

#define GOC_INT(t) Entry{#t, Kind::Int, &t, 1}
#define GOC_INTS(t) Entry{#t, Kind::Int, t, std::size(t)}
#define GOC_SHORT(t) Entry{#t, Kind::Short, &t, 1}
#define GOC_SHORTS(t) Entry{#t, Kind::Short, t, std::size(t)}
#define GOC_RECT(t) Entry{#t, Kind::Rect, &t, 1}
#define GOC_RECTS(t) Entry{#t, Kind::Rect, t, std::size(t)}
#define GOC_BERTH(t) Entry{#t, Kind::Berth, &t, 1}
#define GOC_BERTHS(t) Entry{#t, Kind::Berth, t, std::size(t)}
#define GOC_LABELS(t) Entry{#t, Kind::Label, t, std::size(t)}

const std::vector<Entry>& registry() {
    static const std::vector<Entry> r = {
        GOC_INT(kTabStripLX),     GOC_INT(kTabStripRX),
        GOC_INT(kTabPitch),       GOC_RECT(kCurlTopHit),
        GOC_RECT(kCurlBotHit),    GOC_RECT(kNewsFoldHit),
        GOC_RECT(kHelpPadHit),    GOC_RECTS(kBmHit),
        GOC_RECT(kTogOrdersHit),  GOC_RECT(kTogReportsHit),
        GOC_BERTH(kBLedgerClose),
        GOC_RECT(kVerbBandHit),   GOC_INTS(kMapStripY),
        GOC_INTS(kNewsTabX),      GOC_INTS(kBizBtnX),
        // book_layout.h: the authored berth tables (part 2).
        GOC_INT(kBmBaseX),
        GOC_INT(kBmBaseY),
        GOC_INTS(kBmItemX),
        GOC_INTS(kBmItemY),
        GOC_INT(kSpineX),
        GOC_INT(kSpineY),
        GOC_INT(kCardPlateX),
        GOC_INT(kCardPlateY),
        GOC_INT(kCardSlipX),
        GOC_INT(kCardSlipY),
        GOC_INT(kCardPortX),
        GOC_INT(kCardPortY),
        GOC_INT(kCardPortS),
        GOC_INT(kCardDialX),
        GOC_INT(kCardDialY),
        GOC_INT(kCardBannerX),
        GOC_INT(kCardBannerY),
        GOC_INT(kCardNameX),
        GOC_INTS(kCardNameY),
        GOC_INTS(kCardDigitX),
        GOC_INT(kCardDigitY),
        GOC_INT(kCardMoneyPlateX),
        GOC_INT(kCardMoneyPlateY),
        GOC_INT(kCardPayX),
        GOC_INT(kCardPayY),
        GOC_INT(kCardDemandY),
        GOC_BERTH(kBSpine),
        GOC_BERTH(kBBmBase),
        GOC_BERTHS(kBBmItem),
        GOC_BERTH(kBCurlTop),
        GOC_BERTH(kBCurlBot),
        GOC_BERTH(kBRosterBase),
        GOC_SHORTS(kRosterItemY6),
        GOC_SHORTS(kRosterItemY8),
        GOC_SHORT(kRosterItemX6),
        GOC_SHORT(kRosterItemX8),
        GOC_BERTH(kBRosterBadge),
        GOC_BERTH(kBCardPlate),
        GOC_BERTH(kBCardSlip),
        GOC_BERTH(kBCardPort),
        GOC_BERTH(kBCardDial),
        GOC_BERTH(kBCardBanner),
        GOC_BERTHS(kBCardName),
        GOC_BERTHS(kBCardDigit),
        GOC_BERTH(kBCardMoneyPlate),
        GOC_BERTH(kBCardPay),
        GOC_BERTH(kBCardDemand),
        GOC_BERTH(kBCaptivity),
        GOC_BERTHS(kBCardBtn),
        GOC_BERTH(kBTogOrders),
        GOC_BERTH(kBTogReports),
        GOC_BERTH(kBSquadPlate),
        GOC_BERTH(kBSquadRow0),
        GOC_SHORT(kSquadRowPitch6),
        GOC_SHORT(kSquadRowPitch8),
        GOC_BERTH(kBDetailPlate),
        GOC_BERTH(kBWatermark),
        GOC_BERTH(kBOrdBackdrop),
        GOC_BERTH(kBOrdListPlate),
        GOC_BERTH(kBOrdTray),
        GOC_SHORT(kOrdTrayItemX6),
        GOC_SHORT(kOrdTrayItemX8),
        GOC_SHORTS(kOrdTrayItemY6),
        GOC_SHORTS(kOrdTrayItemY8),
        GOC_BERTH(kBCatCol),
        GOC_SHORTS(kCatItemY8),
        GOC_SHORT(kCatItemX8),
        GOC_SHORTS(kRepItemY6),
        GOC_SHORTS(kRepItemY8),
        GOC_BERTH(kBVerbStrip),
        GOC_SHORT(kVerbItemX6),
        GOC_SHORT(kVerbItemX8),
        GOC_SHORT(kVerbItemY06),
        GOC_SHORT(kVerbItemY08),
        GOC_SHORT(kVerbPitch6),
        GOC_SHORT(kVerbPitch8),
        GOC_BERTH(kBGraphPlate),
        GOC_BERTH(kBGraphIcon0),
        GOC_SHORT(kGraphIconPitch6),
        GOC_SHORT(kGraphIconPitch8),
        GOC_BERTH(kBGraphView0),
        GOC_BERTH(kBHireRow0),
        GOC_SHORT(kHireRowPitch6),
        GOC_SHORT(kHireRowPitch8),
        GOC_BERTH(kBHirePortrait),
        GOC_BERTH(kBSavePlate),
        GOC_BERTH(kBSaveTag),
        GOC_BERTH(kBLoadTag),
        GOC_BERTH(kBSaveSlot0),
        GOC_SHORT(kSaveSlotPitch6),
        GOC_SHORT(kSaveSlotPitch8),
        GOC_BERTH(kBSaveDate0),
        GOC_SHORT(kSaveSlotW),
        GOC_SHORT(kSaveDateW),
        GOC_SHORT(kSaveSlotH6),
        GOC_SHORT(kSaveSlotH8),
        GOC_BERTH(kBOptSlotBg),
        GOC_BERTH(kBOptAccept),
        GOC_BERTH(kBOptReject),
        GOC_BERTH(kBOptQuitBtn),
        GOC_BERTH(kBOptVolBtn),
        GOC_BERTH(kBOptCdBtn),
        GOC_BERTH(kBOptObjBtn),
        GOC_BERTH(kBOptQuitBg),
        GOC_BERTH(kBOptRestart),
        GOC_BERTH(kBOptNewCity),
        GOC_BERTH(kBOptQuitGame),
        GOC_BERTH(kBOptVolBg),
        GOC_BERTH(kBOptSfxKnob),
        GOC_BERTH(kBOptCdKnob),
        GOC_SHORT(kOptKnobTravel6),
        GOC_SHORT(kOptKnobTravel8),
        GOC_BERTH(kBOptMuteSfx),
        GOC_BERTH(kBOptMuteCd),
        GOC_BERTH(kBOptTest),
        GOC_BERTH(kBOptCdBg),
        GOC_BERTH(kBOptRandom),
        GOC_BERTH(kBOptCont),
        GOC_BERTH(kBOptRepeat),
        GOC_BERTH(kBOptGameAmb),
        GOC_BERTH(kBOptIfaceAmb),
        GOC_BERTH(kBOptTrack0),
        GOC_SHORT(kOptTrackPitch6),
        GOC_SHORT(kOptTrackPitch8),
        GOC_SHORT(kOptTrackW6),
        GOC_SHORT(kOptTrackH6),
        GOC_SHORT(kOptTrackW8),
        GOC_SHORT(kOptTrackH8),
        GOC_BERTH(kBOptObjWin),
        GOC_SHORT(kOptObjWinW),
        GOC_SHORT(kOptObjWinH),
        GOC_BERTH(kBMoneyPlate),
        GOC_BERTH(kBMoneyBills),
        GOC_BERTH(kBMoneyTally),
        GOC_BERTH(kBMoneyCash),
        GOC_BERTH(kBMoneyBtnL),
        GOC_BERTH(kBMoneyBtnR),
        // book_tables.h: the label tables (part 2).
        GOC_LABELS(kStanceNames),   GOC_LABELS(kStanceChips),
        GOC_LABELS(kPrisonActChips), GOC_LABELS(kPrisonActLines),
        GOC_LABELS(kRepTabNames),   GOC_LABELS(kOpponentNames),
    };
    return r;
}

#undef GOC_INT
#undef GOC_INTS
#undef GOC_SHORT
#undef GOC_SHORTS
#undef GOC_RECT
#undef GOC_RECTS
#undef GOC_BERTH
#undef GOC_BERTHS
#undef GOC_LABELS

// Overridden labels live here (stable addresses: a deque never moves its
// elements); the tables point into it.
std::deque<std::string>& label_pool() {
    static std::deque<std::string> p;
    return p;
}

std::string quote(const char* s) {
    std::string q = "\"";
    for (const char* c = s ? s : ""; *c; ++c) {
        if (*c == '"' || *c == '\\') q += '\\';
        q += *c;
    }
    return q + "\"";
}

Tokens read_values(const Entry& e) {
    Tokens v;
    const auto num = [&](int x) { v.push_back(std::to_string(x)); };
    for (std::size_t i = 0; i < e.elems; ++i) {
        switch (e.kind) {
            case Kind::Int: num(static_cast<const int*>(e.ptr)[i]); break;
            case Kind::Short: num(static_cast<const short*>(e.ptr)[i]); break;
            case Kind::Rect: {
                const PageRect& r = static_cast<const PageRect*>(e.ptr)[i];
                num(r.x); num(r.y); num(r.w); num(r.h);
                break;
            }
            case Kind::Berth: {
                const B& b = static_cast<const B*>(e.ptr)[i];
                num(b.x6); num(b.y6); num(b.x8); num(b.y8);
                break;
            }
            case Kind::Label:
                v.push_back(quote(static_cast<const char* const*>(e.ptr)[i]));
                break;
        }
    }
    return v;
}

bool is_label(const std::string& t) { return !t.empty() && t[0] == '"'; }
std::string unquote(const std::string& t) {
    std::string s;
    for (std::size_t i = 1; i + 1 < t.size(); ++i) {
        if (t[i] == '\\' && i + 2 < t.size()) ++i;
        s += t[i];
    }
    return s;
}
bool to_int(const std::string& t, int& out) {
    const auto [p, ec] = std::from_chars(t.data(), t.data() + t.size(), out);
    return !t.empty() && ec == std::errc{} && p == t.data() + t.size();
}

// Validate every token for the entry's kind (nothing is written on a
// refusal, so a table is never half-applied).
bool valid(const Entry& e, const Tokens& v) {
    if (v.size() != e.values()) return false;
    for (const std::string& t : v) {
        if (e.kind == Kind::Label) {
            if (!is_label(t)) return false;
            continue;
        }
        int x = 0;
        if (is_label(t) || !to_int(t, x)) return false;
        if ((e.kind == Kind::Short || e.kind == Kind::Berth) &&
            (x < SHRT_MIN || x > SHRT_MAX))
            return false;
    }
    return true;
}

void write_values(const Entry& e, const Tokens& v) {
    const auto num = [&](std::size_t i) {
        int x = 0;
        to_int(v[i], x);
        return x;
    };
    const auto sh = [&](std::size_t i) { return static_cast<short>(num(i)); };
    for (std::size_t i = 0; i < e.elems; ++i) {
        switch (e.kind) {
            case Kind::Int: static_cast<int*>(e.ptr)[i] = num(i); break;
            case Kind::Short: static_cast<short*>(e.ptr)[i] = sh(i); break;
            case Kind::Rect:
                static_cast<PageRect*>(e.ptr)[i] = {num(i * 4), num(i * 4 + 1),
                                                    num(i * 4 + 2),
                                                    num(i * 4 + 3)};
                break;
            case Kind::Berth:
                static_cast<B*>(e.ptr)[i] = {sh(i * 4), sh(i * 4 + 1),
                                             sh(i * 4 + 2), sh(i * 4 + 3)};
                break;
            case Kind::Label: {
                const char** slot = static_cast<const char**>(e.ptr) + i;
                const std::string s = unquote(v[i]);
                if (*slot != nullptr && s == *slot) break;   // unchanged
                label_pool().push_back(s);
                *slot = label_pool().back().c_str();
                break;
            }
        }
    }
}

// The built-in values, captured before anything can override them (every
// entry point takes the snapshot first; the tables are constant-initialized).
const std::vector<Tokens>& defaults() {
    static const std::vector<Tokens> d = [] {
        std::vector<Tokens> out;
        for (const Entry& e : registry()) out.push_back(read_values(e));
        return out;
    }();
    return d;
}

std::string_view trim(std::string_view s) {
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front())))
        s.remove_prefix(1);
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back())))
        s.remove_suffix(1);
    return s;
}

// Split a line into `name = tokens` (a '#' outside a label starts a
// comment). False = malformed (unterminated label, junk between tokens).
bool tokenize(std::string_view rhs, Tokens& out) {
    std::size_t i = 0;
    const auto skip_ws = [&] {
        while (i < rhs.size() &&
               std::isspace(static_cast<unsigned char>(rhs[i])))
            ++i;
    };
    skip_ws();
    if (i >= rhs.size()) return true;
    for (;;) {
        skip_ws();
        if (i >= rhs.size()) return false;   // trailing comma
        std::string tok;
        if (rhs[i] == '"') {
            tok += rhs[i++];
            bool closed = false;
            while (i < rhs.size()) {
                const char c = rhs[i++];
                tok += c;
                if (c == '\\' && i < rhs.size()) {
                    tok += rhs[i++];
                } else if (c == '"') {
                    closed = true;
                    break;
                }
            }
            if (!closed) return false;
        } else {
            while (i < rhs.size() && rhs[i] != ',' &&
                   !std::isspace(static_cast<unsigned char>(rhs[i])))
                tok += rhs[i++];
        }
        out.push_back(tok);
        skip_ws();
        if (i >= rhs.size()) return true;
        if (rhs[i] != ',') return false;
        ++i;
    }
}

// Strip a '#' comment that is not inside a label.
std::string_view strip_comment(std::string_view line) {
    bool in = false;
    for (std::size_t i = 0; i < line.size(); ++i) {
        if (in && line[i] == '\\') {
            ++i;
            continue;
        }
        if (line[i] == '"') in = !in;
        if (!in && line[i] == '#') return line.substr(0, i);
    }
    return line;
}

}  // namespace

LayoutLoadResult apply_layout_text(std::string_view text) {
    (void)defaults();
    LayoutLoadResult res;
    int line_no = 0;
    while (!text.empty()) {
        const std::size_t nl = text.find('\n');
        std::string_view line = text.substr(0, nl);
        text = nl == std::string_view::npos ? std::string_view{}
                                            : text.substr(nl + 1);
        ++line_no;
        line = trim(strip_comment(line));
        if (line.empty()) continue;
        const auto fail = [&](const std::string& why) {
            res.errors.push_back("line " + std::to_string(line_no) + ": " + why);
        };
        const std::size_t eq = line.find('=');
        if (eq == std::string_view::npos) {
            fail("no '='");
            continue;
        }
        const std::string_view name = trim(line.substr(0, eq));
        const Entry* entry = nullptr;
        for (const Entry& e : registry())
            if (name == e.name) entry = &e;
        if (!entry) {
            fail("unknown table '" + std::string(name) + "'");
            continue;
        }
        Tokens vals;
        if (!tokenize(line.substr(eq + 1), vals)) {
            fail("bad value for '" + std::string(name) + "'");
            continue;
        }
        if (vals.size() != entry->values()) {
            fail("'" + std::string(name) + "' takes " +
                 std::to_string(entry->values()) + " values, got " +
                 std::to_string(vals.size()));
            continue;
        }
        if (!valid(*entry, vals)) {
            fail("bad value for '" + std::string(name) + "'");
            continue;
        }
        write_values(*entry, vals);
        ++res.applied;
    }
    return res;
}

LayoutLoadResult load_layout_file(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) {
        LayoutLoadResult r;
        r.errors.push_back("cannot open " + path);
        return r;
    }
    const std::string text{std::istreambuf_iterator<char>(f),
                           std::istreambuf_iterator<char>()};
    return apply_layout_text(text);
}

std::string dump_layout_text() {
    (void)defaults();
    std::ostringstream o;
    o << "# OpenGangsters layout file (FND-20). Built-in = retail.\n";
    for (const Entry& e : registry()) {
        o << e.name << " =";
        const Tokens v = read_values(e);
        for (std::size_t i = 0; i < v.size(); ++i)
            o << (i ? ", " : " ") << v[i];
        o << '\n';
    }
    return o.str();
}

void reset_layout_defaults() {
    const auto& d = defaults();
    const auto& r = registry();
    for (std::size_t i = 0; i < r.size(); ++i) write_values(r[i], d[i]);
}

std::vector<std::string> layout_table_names() {
    std::vector<std::string> out;
    for (const Entry& e : registry()) out.emplace_back(e.name);
    return out;
}

}  // namespace goc::game::ui
