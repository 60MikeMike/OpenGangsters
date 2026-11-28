#include "game/ui/menu_screen.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <sstream>
#include <utility>

#include "assets/heads/heads.h"
#include "core/rng/rng.h"
#include "game/app_assets.h"
#include "game/app_dumps.h"
#include "game/cell_info.h"
#include "game/display_modes.h"
#include "game/menu_catalog.h"
#include "game/page_transitions.h"
#include "game/settings.h"
#include "game/ui/hud_style.h"
#include "game/ui/page_space.h"
#include "game/ui/scaled_blit.h"
#include "platform/audio/audio.h"
#include "platform/sdl/sdl_platform.h"
#include "platform/vfs/vfs.h"
#include "present/views/iso_view.h"

namespace goc::game::ui {

using namespace menu_id;
using goc::assets::Rgba;

namespace {

// The original gang colours on the Change Details swatches (COLORREFs
// 255/65280/16711680/104151 = red/green/blue/gold — 0x63B5D0).
constexpr Rgba kSwatchCol[4] = {{255, 0, 0, 255}, {0, 255, 0, 255},
                                {0, 0, 255, 255}, {215, 150, 1, 255}};

constexpr int kListRows = 8;   // rows inside the list plaque (16px pitch)

// The fallback push button (no Menu Buttons.spr / no font): the recode's
// plain plate.
void draw_plain_button(present::Framebuffer& fb, const MenuWidget& w,
                       bool hover) {
    const WidgetRect& r = w.rect;
    const int scale = 2;
    fill_rect(fb, r.x, r.y, r.w, r.h, hover ? kBtnHover : kBtn);
    outline_rect(fb, r.x, r.y, r.w, r.h, 2, hover ? kGold : kBtnBorder);
    draw_text_centred(fb, r.x + r.w / 2, r.y + (r.h - 7 * scale) / 2, scale,
                      hover ? kGold : kWhite, w.label);
}

// Occupation -> wardrobe outfit class (composer switch 0x53D690 L83-136).
int outfit_for(std::uint8_t occ) {
    switch (occ) {
        case 0x0F: case 0x10: case 0x24: return 6;
        case 0x11: case 0x12: case 0x21: return 4;
        case 0x13: case 0x14: case 0x22: return 9;
        case 0x15: case 0x16: case 0x1A: case 0x1B: case 0x1E: case 0x20:
            return 3;
        case 0x18: return 8;
        case 0x19: case 0x23: return 10;
        case 0x1C: case 0x1D: return 1;
        case 0x1F: return 0;
        default: return 6;
    }
}

// Every record is still a DefaultHST seed (the Clear gate, 0x63C090
// pages 2/3: `+0x9E8` = AND of the rec+100 flags).
bool hof_all_default(const std::vector<HofRecord>& hof) {
    for (const HofRecord& r : hof)
        if (!r.is_default) return false;
    return !hof.empty();
}

}  // namespace

MenuScreen::MenuScreen(const AppContext& app, MenuCatalog& catalog,
                       PageTransitions& transitions, DisplayModes& display,
                       platform::AudioSystem& audio, UiCues& cues,
                       const std::vector<HofRecord>& hof,
                       const int& hof_highlight, const bool& session_live)
    : app_(app), catalog_(catalog), transitions_(transitions),
      display_(display), audio_(audio), cues_(cues), hof_(hof),
      hof_highlight_(hof_highlight), session_live_(session_live) {
    const Settings& settings = app_.settings;
    // Seed the menu state from the store (§A.8 defaults on read-miss).
    state.first = settings.get_str("DEFAULT_FIRSTNAME", "Louie");
    state.nick = settings.get_str("DEFAULT_NICKNAME", "Hothouse");
    state.last = settings.get_str("DEFAULT_SECONDNAME", "Drake");
    state.economy = std::clamp(settings.get_int("DEFAULT_ECONOMY", 1), 0, 2);
    state.opponents =
        std::clamp(settings.get_int("DEFAULT_OPPONENTS", 1), 0, 3);
    state.money =
        std::clamp(settings.get_int("DEFAULT_MONEY", 6000), 3000, 10000);
    state.hoods = std::clamp(settings.get_int("DEFAULT_HOODS", 6), 6, 10);
    state.businesses =
        std::clamp(settings.get_int("DEFAULT_TERRITORY", 1), 1, 10);
    state.gametype = std::clamp(settings.get_int("DEFAULT_GAMETYPE", 0), 0, 3);
    state.sg_power =
        std::clamp(settings.get_int("DEFAULT_SGPOWER", 20), 20, 100);
    state.sg_wealth = std::clamp(
        settings.get_int("DEFAULT_SGWEALTH", 100000), 100000, 500000);
    state.sg_territory =
        std::clamp(settings.get_int("DEFAULT_SGTERRITORY", 100), 100, 500);
    state.opt_sound = settings.get_int("SP_SOUND", 1) != 0;
    state.opt_cd = settings.get_int("SP_CD", 1) != 0;
    state.opt_mouse_rev = settings.get_int("SP_MOUSE", 0) != 0;
    // SP_VSYNC is live state now (applied right after the window
    // is constructed — the ctor defaults ON).
    state.opt_vsync = settings.get_int("SP_VSYNC", 1) != 0;

    // Heads_countAndSeedVariants 0x647350 — the distinct male head
    // ids over the 14 ethnic groups (a 64-byte seen map keyed by the id
    // byte) count into +0xAA0 (the female cycler's floor: 33 on the stock
    // data); the per-gender head mirrors seed male 0 / female that count
    // (the first female id); the variant counters start at zero (the menu
    // object's zero-fill — retail never inverts stored parts into them).
    const auto& heads_cat = app_.assets.heads_cat;
    if (heads_cat) {
        std::array<char, 256> seen{};
        for (const auto& g : heads_cat->categories())
            for (std::uint32_t m : g.male_heads)
                if (!seen[m & 0xFF]) {
                    seen[m & 0xFF] = 1;
                    ++male_count_;
                }
    }
    state.head_m = 0;
    state.head_f = male_count_;
    // The identity + the colour from the store (0x63A550 / 0x63A950), and
    // the current gender's mirror as if placed — page 5 is only reachable
    // through page 4, whose build places the portrait.
    refresh_identity();
    refresh_colour();
    (state.gender != 0 ? state.head_f : state.head_m) = state.head_id;
}

// ---- identity -------------------------------------------------------------

bool MenuScreen::name_char_allowed(int field_id, unsigned char c) {
    // (0x642230 / the 0x636EF0 allow strings): letters, the
    // Latin-1 block 0xC0-0xFF, and the space on the nickname + surname.
    if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c >= 0xC0)
        return true;
    return c == ' ' && (field_id == kIdEditNick || field_id == kIdEditLast);
}

std::uint32_t MenuScreen::cycle_head(std::uint32_t head, bool female,
                                     std::uint32_t male_count, int dir) {
    // 0x63C090 page 5 (+0x1A74 / +0x1A78; the jump tables 0x641DC4 /
    // 0x641DF0): the male skip set {2,5,8,11,13,14,17,20,22,23} remaps to
    // the neighbour in the step's direction.
    int v = static_cast<int>(head) + (dir < 0 ? -1 : 1);
    if (female) {
        if (dir < 0) {
            if (static_cast<int>(male_count) > v) v = 49;
        } else if (v > 50) {
            v = static_cast<int>(male_count);
        }
        return static_cast<std::uint32_t>(v);
    }
    if (dir < 0) {
        if (v < 0) v = 24;
        switch (v) {
            case 2: v = 1; break;
            case 5: v = 4; break;
            case 8: v = 7; break;
            case 11: v = 10; break;
            case 13: case 14: v = 12; break;
            case 17: v = 16; break;
            case 20: v = 19; break;
            case 22: case 23: v = 21; break;
            default: break;
        }
    } else {
        if (v >= 24) v = 0;
        switch (v) {
            case 2: v = 3; break;
            case 5: v = 6; break;
            case 8: v = 9; break;
            case 11: v = 12; break;
            case 13: case 14: v = 15; break;
            case 17: v = 18; break;
            case 20: v = 21; break;
            case 22: case 23: v = 24; break;
            default: break;
        }
    }
    return static_cast<std::uint32_t>(v);
}

MenuScreen::FaceParts MenuScreen::decode_variant(int counter, std::uint32_t H,
                                                 std::uint32_t E,
                                                 std::uint32_t N,
                                                 std::uint32_t M) {
    // The +0xAA8[1000] table holds (byte)i (0x647350): the counter aliases
    // mod 256 before the mixed-radix chain (E8). A zero radix skips its
    // division, as the retail guards do.
    int c = counter & 0xFF;
    const auto take = [&c](std::uint32_t r) {
        if (r == 0) return 0;
        const int v = c % static_cast<int>(r);
        c /= static_cast<int>(r);
        return v;
    };
    FaceParts p;
    p.hair = take(H);
    p.eyes = take(E);
    p.nose = take(N);
    p.mouth = M ? c % static_cast<int>(M) : 0;
    return p;
}

bool MenuScreen::roll_first_run_identity(Settings& s,
                                         const assets::HeadsCatalog* heads,
                                         std::uint32_t seed) {
    if (s.has("DEFAULT_GENDER") || heads == nullptr ||
        heads->categories().empty() || heads->heads().empty())
        return false;
    // 0x63A550 L34-63 in its draw order; rand() = the MSVC CRT stream.
    core::Msvc1998Rng rng(seed);
    const auto crt_rand = [&rng] { return static_cast<int>(rng.next_u32()); };
    s.set_int("DEFAULT_GENDER", 0);
    const int ethnic = crt_rand() % 14;
    s.set_int("DEFAULT_ETHNICGROUP", ethnic);
    const std::size_t g = std::min(static_cast<std::size_t>(ethnic),
                                   heads->categories().size() - 1);
    const int count =
        static_cast<int>(heads->categories()[g].male_heads.size());
    const int head = count > 0 ? crt_rand() % count : 0;
    s.set_int("DEFAULT_HEAD", head);
    const std::uint32_t h = static_cast<std::uint32_t>(head);
    s.set_int("DEFAULT_HAIR", crt_rand() % static_cast<int>(heads->feat(h, 4)));
    s.set_int("DEFAULT_EYES", crt_rand() % static_cast<int>(heads->feat(h, 3)));
    s.set_int("DEFAULT_NOSE", crt_rand() % static_cast<int>(heads->feat(h, 2)));
    s.set_int("DEFAULT_MOUTH",
              crt_rand() % static_cast<int>(heads->feat(h, 5)));
    return true;
}

// 0x63A550: the identity from the store — gender bit (DEFAULT_GENDER &
// 0x7F), ethnic group, the head id (& 0x3F, face bits 0-5) and the four
// parts at their face-bit widths (hair & 3, eyes & 7, nose & 1, mouth & 7);
// first the read-miss roll (E10/E18). The CRT stream is reduced to a
// fresh Msvc1998Rng on the steady clock's milliseconds — retail's draws
// came from srand(GetTickCount()) (0x7215B0) plus whatever ran before, a
// position no recode state can reproduce; the distribution is the same.
void MenuScreen::refresh_identity() {
    roll_first_run_identity(
        app_.settings,
        app_.assets.heads_cat ? &*app_.assets.heads_cat : nullptr,
        static_cast<std::uint32_t>(
            std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now().time_since_epoch())
                .count()));
    const Settings& s = app_.settings;
    state.gender = (s.get_int("DEFAULT_GENDER", 0) & 0x7F) != 0 ? 1 : 0;
    state.ethnic = s.get_int("DEFAULT_ETHNICGROUP", 0) & 0xFF;
    state.head_id =
        static_cast<std::uint32_t>(s.get_int("DEFAULT_HEAD", 0)) & 0x3Fu;
    state.hair = s.get_int("DEFAULT_HAIR", 0) & 0x3;
    state.eyes = s.get_int("DEFAULT_EYES", 0) & 0x7;
    state.nose = s.get_int("DEFAULT_NOSE", 0) & 0x1;
    state.mouth = s.get_int("DEFAULT_MOUTH", 0) & 0x7;
}

// 0x63A7F0 Menu_placePortrait: refresh the identity, then mirror its head
// into the current gender's slot (+0xA48 male / +0xA4C female).
void MenuScreen::place_portrait() {
    refresh_identity();
    (state.gender != 0 ? state.head_f : state.head_m) = state.head_id;
}

// 0x6475D0 fe_SaveFaceParts: the ACTIVE gender's variant counter decoded
// with the radices of the identity's current head (+0x0C & 0x3F — read
// before a just-written DEFAULT_HEAD is re-read by the placement), written
// to the store.
void MenuScreen::save_face_parts() {
    const auto& heads_cat = app_.assets.heads_cat;
    if (!heads_cat || heads_cat->heads().empty()) return;
    const std::uint32_t head = state.head_id;
    const FaceParts p = decode_variant(
        variant_counter(), heads_cat->feat(head, 4), heads_cat->feat(head, 3),
        heads_cat->feat(head, 2), heads_cat->feat(head, 5));
    Settings& s = app_.settings;
    s.set_int("DEFAULT_HAIR", p.hair);
    s.set_int("DEFAULT_EYES", p.eyes);
    s.set_int("DEFAULT_NOSE", p.nose);
    s.set_int("DEFAULT_MOUTH", p.mouth);
}

// 0x63A950's colour read: DEFAULT_COLOUR (seeded 0 on a read miss) — the
// flag pair and the swatch row follow the STORE, not a page-local copy.
void MenuScreen::refresh_colour() {
    Settings& s = app_.settings;
    if (!s.has("DEFAULT_COLOUR")) s.set_int("DEFAULT_COLOUR", 0);
    state.colour = std::clamp(s.get_int("DEFAULT_COLOUR", 0), 0, 3);
}

std::uint32_t MenuScreen::face_bits() const {
    return (state.head_id & 0x3Fu) |
           (static_cast<std::uint32_t>(state.hair & 0x3) << 6) |
           (static_cast<std::uint32_t>(state.eyes & 0x7) << 8) |
           (static_cast<std::uint32_t>(state.nose & 0x1) << 11) |
           (static_cast<std::uint32_t>(state.mouth & 0x7) << 12) | 0x8000u;
}

const assets::Sprite* MenuScreen::leader_portrait() {
    const auto& heads_cat = app_.assets.heads_cat;
    if (!heads_cat || heads_cat->heads().empty()) return nullptr;
    const std::uint64_t key =
        static_cast<std::uint64_t>(face_bits()) |
        (static_cast<std::uint64_t>(state.gender != 0 ? 1 : 0) << 32);
    if (key != portrait_key_) {
        // The identity's own parts (the store's DEFAULT_HAIR..MOUTH via
        // 0x63A550) on the head; boss suit for the male pools, the female
        // wardrobes carry the composer's occupation-30 class (3) — the
        // male class 6 resolves to the msf.spr lavaliere-ribbon glyph on
        // female wardrobes (QA note).
        assets::Appearance a;
        a.head = state.head_id;
        a.hair = static_cast<std::uint32_t>(state.hair);
        a.eyes = static_cast<std::uint32_t>(state.eyes);
        a.nose = static_cast<std::uint32_t>(state.nose);
        a.mouth = static_cast<std::uint32_t>(state.mouth);
        a.outfit_class = state.gender != 0 ? 3 : 6;
        a.seed = 1 + state.head_id;   // deterministic under-layer rolls
        portrait_img_ = heads_cat->compose(a, 64);
        portrait_key_ = key;
    }
    return portrait_img_.w > 0 ? &portrait_img_ : nullptr;
}

// ---- briefing deck (page 18) -----------------------------------------------

// Briefing deck: Tutorials/Tutorial1.xtx {BMP, WAV} pairs (Tutorial_
// loadOverview 0x64A0E0 — the Overview button always loads deck 1: its arg
// is hardcoded 0 → "Tutorial%i" % 1; only Tutorial1 ships a page list).
void MenuScreen::load_brief_deck() {
    if (brief_deck_) return;
    // (2026-11-04, retail-exact): the deck is exactly the shipped
    // page list — the recode-authored UX10-01(b) "intel-loop" slide is gone.
    if (auto p = app_.vfs.resolve("Tutorials/Tutorial1.xtx"))
        brief_deck_ = data::TutorialPageList::load(p->string());
}

// Show slide `idx`: backdrop from the deck's BMP path, narration WAV on the
// dedicated voice, nav gate re-latched (buttons return when the voice
// drains — or immediately when sound is off/missing, since the retail gate
// watches an actual voice handle).
void MenuScreen::brief_show_page(int idx) {
    if (!brief_deck_) return;
    const auto& pages = brief_deck_->pages();
    idx = std::clamp(idx, 0, static_cast<int>(pages.size()) - 1);
    state.brief_idx = idx;
    state.brief_armed = false;
    if (brief_slide_idx_ != idx) {
        brief_slide_bmp_.reset();
        const std::string& bmp = pages[static_cast<std::size_t>(idx)].bmp;
        if (auto p = app_.vfs.resolve(bmp))
            brief_slide_bmp_ = assets::load_bmp8(p->string());
        brief_slide_idx_ = idx;
    }
    audio_.voice_stop();
    const std::string& wav = pages[static_cast<std::size_t>(idx)].wav;
    if (!wav.empty()) {
        if (auto p = app_.vfs.resolve(wav)) {
            const platform::SoundBuffer nar =
                platform::load_wav_sound(p->string());
            if (nar.valid()) audio_.voice_start(nar);
        }
    }
}

void MenuScreen::apply_dump_page(const MenuDumpPage& dp) {
    if (dp.page != MenuPage::Main) state.page = dp.page;
    if (dp.sel >= 0) state.sel = dp.sel;
    if (dp.hof_page >= 0) state.hof_page = dp.hof_page;
    if (dp.page == MenuPage::Briefing) {
        load_brief_deck();
        if (brief_deck_) brief_show_page(dp.briefing);
        state.brief_armed = true;
    }
}

// ---- display services -------------------------------------------------------

int MenuScreen::res_w(int fb) const {
    return window_ && window_->width() > 0 ? window_->width() : fb;
}
int MenuScreen::res_h(int fb) const {
    return window_ && window_->height() > 0 ? window_->height() : fb;
}

void MenuScreen::apply_resolution(int w, int h) {
    if (window_) display_.apply_resolution(*window_, app_.settings, w, h);
}

void MenuScreen::apply_window_mode(bool fs) {
    if (window_) display_.apply_window_mode(*window_, app_.settings, fs);
}

// ---- per frame --------------------------------------------------------------

void MenuScreen::tick(double dt) {
    state.status_t = std::max(0.0, state.status_t - dt);
    state.caret_t += dt;   // Caret blink clock
    // p18 narration watch (Menu_frameTick 0x63BD00): the nav buttons build
    // the frame the slide's voice finishes draining. With sound off / a
    // missing WAV the voice never started, so the gate opens immediately —
    // same observable as retail's "voice not playing" test (0x730F80).
    if (state.page == MenuPage::Briefing && !state.brief_armed &&
        !audio_.voice_playing())
        state.brief_armed = true;
}

void MenuScreen::layout(const FrameContext& fc) {
    const MenuState& ms = state;
    std::vector<MenuWidget>& ws = items_;
    ws.clear();
    fb_w_ = fc.fb.w;
    fb_h_ = fc.fb.h;
    const PageSpace ps = canvas_space(fc.fb.w, fc.fb.h);
    const auto rect = [&](int x, int y, int w, int h) {
        return WidgetRect{ps.X(x), ps.Y(y), ps.W(w), ps.W(h)};
    };
    // Push-button: face pair picked by original width (§4.1 owner-draw).
    const auto add = [&](int id, int x, int y, int w, int h,
                         const std::string& label, bool enabled,
                         bool selected = false) {
        MenuWidget wd;
        wd.id = id;
        wd.rect = rect(x, y, w, h);
        wd.label = label;
        wd.enabled = enabled;
        wd.selected = selected;
        if (w >= 192) { wd.face_n = 0; wd.face_d = 15; }
        else if (w >= 128) { wd.face_n = 9; wd.face_d = 12; }
        else { wd.face_n = 1; wd.face_d = 11; }
        ws.push_back(wd);
    };
    const auto add_edit = [&](int id, int x, int y, int w, int h,
                              const std::string* text) {
        MenuWidget wd;
        wd.id = id;
        wd.rect = rect(x, y, w, h);
        wd.edit = true;
        wd.edit_text = text;
        wd.selected = (ms.focus_id == id);
        ws.push_back(wd);
    };
    // Slider (Q8): groove + thumb at the original SB_CTL rects; the label
    // carries the mapped display value (drawn in the value box).
    const auto add_slider = [&](int id, int x, int y, int w, int h, int lo,
                                int hi, int pos, bool enabled,
                                const std::string& value_text) {
        MenuWidget wd;
        wd.id = id;
        wd.rect = rect(x, y, w, h);
        wd.label = value_text;
        wd.slider = true;
        wd.s_min = lo;
        wd.s_max = hi > lo ? hi : lo + 1;
        wd.s_pos = std::clamp(pos, lo, hi);
        wd.enabled = enabled;
        ws.push_back(wd);
    };
    // Art hotspot (0x645FF0): the sprite frame IS the clickable.
    const auto add_art = [&](int id, int x, int y, int w, int h, int frame,
                             bool enabled = true) {
        MenuWidget wd;
        wd.id = id;
        wd.rect = rect(x, y, w, h);
        wd.art_frame = frame;
        wd.enabled = enabled;
        ws.push_back(wd);
    };
    // A windowless art widget (0x645FF0, type 10): painted, never routed.
    const auto add_decor = [&](int id, int x, int y, int w, int h,
                               int frame) {
        add_art(id, x, y, w, h, frame);
        ws.back().decor = true;
    };
    // (D6/E13): Menu_setGangColourSwatch 0x63A950(x, y, size) — the
    // gang-flag pair from Flags.spr, frames 2*(4*size + colour) and +1, at
    // (x,y) and (x+112,y), each art widget sized by its own frame (0x645FF0
    // rect = the frame's width x height). The colour is the store's
    // DEFAULT_COLOUR (refresh_colour at every page 4/5 build + the swatch).
    const auto add_flag_pair = [&](int x, int y, int size) {
        const auto& flags = app_.assets.menu_flags;
        for (int k = 0; k < 2; ++k) {
            const int frame = 2 * (4 * size + ms.colour) + k;
            int fw = 0, fh = 0;
            if (flags && static_cast<std::size_t>(frame) < flags->size()) {
                fw = (*flags)[static_cast<std::size_t>(frame)].w;
                fh = (*flags)[static_cast<std::size_t>(frame)].h;
            }
            if (fw <= 0 || fh <= 0) continue;   // bank missing: no flag
            add_decor(kIdDecor, x + 112 * k, y, fw, fh, frame);
            ws.back().art_bank = 1;
        }
    };
    // List rows (Scenarios / Load / Tutorials): text rows inside the page
    // art's black plaque (~page-space 47..462 x 28..172). menus P2-4: rows
    // sit 4px below the page art's frame border (border ends at page y=37)
    // on the dark list plaque the render pass draws - row 0 used to cut
    // through the border.
    const auto add_rows = [&](const std::vector<std::string>& entries,
                              bool dead_invalid) {
        const int n = static_cast<int>(entries.size());
        for (int row = 0; row < kListRows; ++row) {
            const int i = ms.scroll + row;
            if (i >= n) break;
            const std::string& entry = entries[static_cast<std::size_t>(i)];
            std::string label = catalog_.display_name(entry);
            // obs-2: middle-elide instead of tail-truncate — the stem
            // suffix is the tell-apart tail, so dup stems under the row cap
            // stayed identical rows.
            if (label.size() > 44)
                label = label.substr(0, 22) + ".." +
                        label.substr(label.size() - 20);
            MenuWidget wd;
            wd.id = kIdListBase + i;
            wd.rect = rect(64, 42 + 16 * row, 376, 15);
            wd.label = label;
            wd.text_row = true;
            // corrupt/unreadable .gocsave rows are dead.
            if (dead_invalid)
                wd.enabled = catalog_.gocsave_invalid.count(entry) == 0;
            ws.push_back(wd);
        }
        // (Q10): the listbox's vertical scrollbar.
        // Retail's lists are native Win32 listboxes (64,38,512,180) whose
        // WS_VSCROLL bar shows while the rows overflow the box: line
        // arrows at both ends (SB_LINEUP / SB_LINEDOWN = one row), the
        // track between them (a press above / below the thumb pages by
        // the visible rows, SB_PAGEUP / SB_PAGEDOWN) and a proportional
        // thumb that drags (SB_THUMBTRACK); the last top row is n - rows.
        // Berths: the plaque's right edge where the recode's -/+ page
        // buttons sat (444, rows 42..170); skin = the SB_CTL slider's.
        if (n > kListRows) {
            MenuWidget up;
            up.id = kIdScrollUp;
            up.rect = rect(444, 42, 16, 15);
            up.scroll_part = -1;
            ws.push_back(up);
            MenuWidget track;
            track.id = kIdScrollTrack;
            track.rect = rect(444, 57, 16, 98);
            track.scroll_part = 2;
            track.s_min = 0;
            track.s_max = n - kListRows;
            track.s_pos = std::clamp(ms.scroll, 0, n - kListRows);
            track.s_page = kListRows;
            ws.push_back(track);
            MenuWidget dn;
            dn.id = kIdScrollDown;
            dn.rect = rect(444, 155, 16, 15);
            dn.scroll_part = 1;
            ws.push_back(dn);
        }
    };
    switch (ms.page) {
        case MenuPage::Main: {
            // 8 buttons X=224 W=192 H=24, 40px pitch from y=87 (builder
            // 0x635480; layout matches the strips painted in the BMP).
            static const char* kLabels[8] = {
                "New Game", "Continue Previous Game", "Load Game",
                "Multiplayer Game", "Tutorial", "Hall of Fame", "Credits",
                "Quit"};
            for (int i = 0; i < 8; ++i) {
                const int id = kIdNewGame + i;
                bool enabled = true;
                if (id == kIdContinue)
                    enabled = enabled &&
                              (session_live_ || catalog_.boot_autosave_present ||
                               !catalog_.save_entries.empty());
                if (id == kIdLoadGame)
                    enabled = enabled && !catalog_.load_entries.empty();
                if (id == kIdMultiplayer)
                    enabled = false;   // dropped-arch subsystem (L rows)
                if (id == kIdTutorial)
                    enabled = enabled && !catalog_.tut_entries.empty();
                add(id, 224, 87 + 40 * i, 192, 24, kLabels[i], enabled);
            }
            break;
        }
        case MenuPage::Scenarios:
        case MenuPage::LoadGame: {
            // Entries are text rows inside the page art's black plaque;
            // buttons at original rects.
            const auto& entries = ms.page == MenuPage::Scenarios
                                      ? catalog_.scen_entries
                                      : catalog_.load_entries;
            const int n = static_cast<int>(entries.size());
            add_rows(entries, true);
            bool can_load = ms.sel >= 0 && ms.sel < n;
            // robustness obs-1: an unreadable retail slot warns in the desc
            // panel but left Load lit-and-inert — grey it like the corrupt
            // GOCS rows do at peek (the peek is cached).
            if (can_load && ms.page == MenuPage::LoadGame) {
                const std::string& sent =
                    entries[static_cast<std::size_t>(ms.sel)];
                if (sent.rfind("save:", 0) == 0 && !catalog_.retail_peek(sent).ok)
                    can_load = false;
            }
            add(kIdPagePrimary, 64, 440, 128, 24,
                ms.page == MenuPage::Scenarios ? "Load Scenario" : "Load Game",
                can_load);
            add(kIdPageCancel, 448, 440, 128, 24, "Cancel", true);
            break;
        }
        case MenuPage::HallOfFame:
            // HoF1/HoF2 nav + Clear (0x63C090 pages 2/3): Next Best
            // (48,440) flips podium -> Top Gangsters; the same slot reads
            // "Top Gangsters" on page 3; Clear (256,440) disabled when
            // every record is still a DefaultHST seed; the inline
            // are-you-sure pair replaces the row while confirming.
            if (ms.hof_clear) {
                add(kIdHofYes, 184, 440, 128, 24, "Yes", true);
                add(kIdHofNo, 328, 440, 128, 24, "No", true);
            } else {
                add(kIdHofNext, 48, 440, 128, 24,
                    ms.hof_page == 0 ? "Next Best" : "Top Gangsters", true);
                add(kIdHofClear, 256, 440, 128, 24, "Clear",
                    !hof_all_default(hof_));
                add(kIdPageCancel, 464, 440, 128, 24, "Exit", true);
            }
            break;
        case MenuPage::NewGame:
            // p4 builder 0x636C60: Change Details (256,144), Game Options
            // (256,336), Start Game (64,440), Cancel (448,440); the flag
            // pair 0x40144C(240,40,1) beside the portrait (D6).
            add_flag_pair(240, 40, 1);
            add(kIdChangeDetails, 256, 144, 128, 24, "Change Details", true);
            add(kIdGameOptions, 256, 336, 128, 24, "Game Options", true);
            add(kIdPagePrimary, 64, 440, 128, 24, "Start Game", true);
            add(kIdPageCancel, 448, 440, 128, 24, "Cancel", true);
            break;
        case MenuPage::ChangeDetails: {
            // p5 builder 0x636EF0 (L43-79): the gender toggle (272,100,96,32)
            // Menu Buttons fr 3 male / 4 female (R6/E4); the head ◄ ►
            // (272,132)/(336,132) and variant ◄ ► (272,164)/(336,164)
            // buttons, 32x32, fr 5 / fr 6 (E5/E6); the decor art fr 8
            // @(304,132) and fr 7 @(304,164) between them — windowless art
            // widgets (0x645FF0), inert (E7); name rows (labels y=212/252/
            // 294), colour swatches 32x32 y=365 x=256.., OK/Cancel y=416.
            // The photo at (288,28) is a windowless photo widget (type 9,
            // 0x645C30): drawn with the page labels, never routed.
            add_art(kIdTogGender, 272, 100, 96, 32, ms.gender != 0 ? 4 : 3);
            add_art(kIdHeadPrev, 272, 132, 32, 32, 5);
            add_art(kIdHeadNext, 336, 132, 32, 32, 6);
            add_art(kIdVarPrev, 272, 164, 32, 32, 5);
            add_art(kIdVarNext, 336, 164, 32, 32, 6);
            add_decor(kIdDecor, 304, 132, 32, 32, 8);
            add_decor(kIdDecor, 304, 164, 32, 31, 7);
            // The flag pair 0x40144C(240,28,0) beside the photo (E13).
            add_flag_pair(240, 28, 0);
            add_edit(kIdEditFirst, 240, 228, 160, 18, &ms.first);
            add_edit(kIdEditNick, 240, 268, 160, 18, &ms.nick);
            add_edit(kIdEditLast, 240, 310, 160, 18, &ms.last);
            for (int i = 0; i < 4; ++i) {
                MenuWidget wd;
                wd.id = kIdSwatch0 + i;
                wd.rect = rect(256 + 32 * i, 365, 32, 32);
                wd.swatch = true;
                wd.tint = kSwatchCol[i];
                wd.selected = (ms.colour == i);
                ws.push_back(wd);
            }
            add(kIdPagePrimary, 64, 416, 128, 24, "OK", true);
            add(kIdPageCancel, 448, 416, 128, 24, "Cancel", true);
            break;
        }
        case MenuPage::GameOptions:
            // p6 builder 0x6372C0. Mode row (y=46, F2): Normal clears the
            // gametype (disabled when already 0 = radio-by-disable),
            // Scenarios opens the scenario list (p7), Short Game opens page
            // 8. Resolution row (retail F7: 640/800/1024 radios filtered by
            // EnumDisplayModes, permanently greyed since the recode window
            // went free-size): re-armed as a prev/next cycler over the
            // display's real mode list — arrows flank the value plaque the
            // paint pass draws at (94,240,140,16), inside the original row
            // strip (66..266, y=240). The window-mode toggle rides the same
            // row (270..374 — clear of the slider column at 390):
            // radio-style selected art while borderless fullscreen is on,
            // applies LIVE like the cycler. While fullscreen the cycler
            // greys (the retail F7 availability semantic: the client is the
            // desktop by definition; cycling would only touch the HIDDEN
            // windowed geometry — a dead or invisible control either way)
            // and the plaque annotates "(Fullscreen)"; the saved windowed
            // size stays untouched, so restoring re-arms the cycler exactly
            // where it was.
            add(kIdNewGame, 64, 46, 128, 24, "Normal", ms.gametype != 0);
            add(kIdContinue, 256, 46, 128, 24, "Scenarios", true,
                ms.gametype == 0);
            add(kIdLoadGame, 448, 46, 128, 24, "Short Game", true,
                ms.gametype != 0);
            add(kIdResPrev, 66, 240, 24, 16, "<", !display_.fullscreen);
            add(kIdResNext, 238, 240, 24, 16, ">", !display_.fullscreen);
            add(kIdWinMode, 270, 240, 104, 16, "Fullscreen", true,
                display_.fullscreen);
            add(kIdEcoWeak, 66, 282, 64, 16, "Weak", true, ms.economy == 0);
            add(kIdEcoNormal, 134, 282, 64, 16, "Normal", true, ms.economy == 1);
            add(kIdEcoStrong, 202, 282, 64, 16, "Strong", true, ms.economy == 2);
            add(kIdOpp0, 32, 324, 64, 16, "Passive", true, ms.opponents == 0);
            add(kIdOpp1, 100, 324, 64, 16, "Normal", true, ms.opponents == 1);
            add(kIdOpp2, 168, 324, 64, 16, "Aggressive", true, ms.opponents == 2);
            add(kIdOpp3, 236, 324, 64, 16, "Random", true, ms.opponents == 3);
            // F6 sliders at the SB_CTL rects; value boxes at (525,y).
            // Money 30..100 -> $ = 100 x pos; hoods 6..10; biz 1..10.
            add_slider(kIdSlMoney, 390, 240, 128, 16, 30, 100, ms.money / 100,
                       true, "$" + std::to_string(ms.money));
            add_slider(kIdSlHoods, 390, 282, 128, 16, 6, 10, ms.hoods, true,
                       std::to_string(ms.hoods));
            add_slider(kIdSlBiz, 390, 324, 128, 16, 1, 10, ms.businesses, true,
                       std::to_string(ms.businesses));
            add(kIdRestoreDefaults, 256, 356, 128, 24, "Restore Defaults", true);
            add(kIdPagePrimary, 64, 440, 128, 24, "OK", true);
            add(kIdGameOptions, 256, 440, 128, 24, "Advanced Options", true);
            add(kIdPageCancel, 448, 440, 128, 24, "Cancel", true);
            break;
        case MenuPage::ShortGame: {
            // p8 builder 0x638810: win-type radio (selected = disabled),
            // three sliders + read-only value edits at (420,y); only the
            // selected type's slider is live (H6).
            add(kIdSgPower, 256, 62, 128, 24, "Power", ms.gametype != 3,
                ms.gametype == 3);
            add(kIdSgWealth, 256, 169, 128, 24, "Wealth", ms.gametype != 2,
                ms.gametype == 2);
            add(kIdSgTerritory, 256, 276, 128, 24, "Territory",
                ms.gametype != 1, ms.gametype == 1);
            add_slider(kIdSlSgPower, 156, 94, 256, 16, 20, 100, ms.sg_power,
                       ms.gametype == 3, std::to_string(ms.sg_power));
            add_slider(kIdSlSgWealth, 156, 201, 256, 16, 1000, 5000,
                       ms.sg_wealth / 100, ms.gametype == 2,
                       "$" + std::to_string(ms.sg_wealth));
            add_slider(kIdSlSgTerr, 156, 308, 256, 16, 100, 500,
                       ms.sg_territory, ms.gametype == 1,
                       std::to_string(ms.sg_territory));
            add(kIdPagePrimary, 64, 440, 128, 24, "OK", true);
            add(kIdPageCancel, 448, 440, 128, 24, "Cancel", true);
            break;
        }
        case MenuPage::AdvancedOptions: {
            // p9 builder 0x639290: tick/cross art toggles (fr 13 ON / fr 14
            // OFF) at x=208, labels beside. (wave-15): VSYNC is LIVE
            // (SP_VSYNC -> Window::set_vsync); MMX remains the one
            // dropped-arch row (I5) and draws GREYED so its inertness is
            // readable.
            const auto toggle = [&](int id, int y, bool on, bool enabled) {
                add_art(id, 208, y, 32, 32, on ? 13 : 14, enabled);
            };
            toggle(kIdTogSound, 71, ms.opt_sound, true);
            toggle(kIdTogCd, 127, ms.opt_cd, true);
            toggle(kIdTogVsync, 183, ms.opt_vsync, true);
            toggle(kIdTogMmx, 239, true, false);
            toggle(kIdTogMouse, 295, ms.opt_mouse_rev, true);
            // Retail's front end has NO volume
            // controls - the recode-placed A-03 mixer sliders moved to the
            // in-game Game Options view's Volume panel (book tab 707).
            add(kIdPagePrimary, 64, 440, 128, 24, "OK", true);
            add(kIdRestoreDefaults, 256, 440, 128, 24, "Restore Defaults",
                true);
            add(kIdPageCancel, 448, 440, 128, 24, "Cancel", true);
            break;
        }
        case MenuPage::Tutorials: {
            // p11 builder 0x639D00: listbox rows from the Tutorial.xtx ring
            // list; Load Tutorial (64,440; disabled until a row is
            // selected), Overview (256,440), Cancel (448,440).
            const int n = static_cast<int>(catalog_.tut_entries.size());
            add_rows(catalog_.tut_entries, false);
            add(kIdPagePrimary, 64, 440, 128, 24, "Load Tutorial",
                ms.sel >= 0 && ms.sel < n);
            add(kIdOverview, 256, 440, 128, 24, "Overview", true);
            add(kIdPageCancel, 448, 440, 128, 24, "Cancel", true);
            break;
        }
        case MenuPage::Briefing:
            // p18: NO furniture while the narration plays — the retail
            // frameTick builds Previous (only past slide 0) / Cancel / Next
            // at (64/256/448,440,130,24) once the voice drains.
            if (ms.brief_armed) {
                if (ms.brief_idx > 0)
                    add(kIdBriefPrev, 64, 440, 130, 24, "Previous", true);
                add(kIdPageCancel, 256, 440, 130, 24, "Cancel", true);
                add(kIdBriefNext, 448, 440, 130, 24, "Next", true);
            }
            break;
    }
    // The interaction geometry: one ui::Widget per ENABLED item, in item
    // order (the first enabled item under a press takes it — a disabled
    // control is transparent to clicks, like the greyed Win32 button; the
    // windowless art widgets never route).
    widgets_.clear();
    int focus = 0;
    for (std::size_t i = 0; i < ws.size(); ++i) {
        MenuWidget& item = ws[i];
        if (!item.enabled || item.decor) continue;
        item.widget = static_cast<int>(widgets_.size());
        widgets_.add(item.id, item.rect,
                     [this, i] { activate(items_[i], click_x_); }, focus++);
    }
}

int MenuScreen::hit(const FrameContext& fc, float x, float y) const {
    (void)fc;
    widgets_.hover(x, y);
    return -1;
}

bool MenuScreen::click(FrameContext& fc, float x, float y) {
    (void)fc;
    click_x_ = x;
    click_y_ = y;
    const bool hit_any = widgets_.click(x, y);
    if (hit_any) cues_.play(UiCue::Click);
    if (!hit_any) state.focus_id = 0;   // click-away unfocus
    return hit_any;
}

// ---- navigation ---------------------------------------------------------------

void MenuScreen::to_page_now(MenuPage p) {
    state.page = p;
    state.sel = -1;
    state.scroll = 0;
    state.focus_id = 0;
    state.drag_id = 0;
    state.hof_page = 0;
    state.hof_clear = false;
    // The page 4 / page 5 builders place the portrait (0x404A70 ->
    // 0x63A7F0: the identity re-read + the head mirror) and the flag pair
    // (0x40144C -> 0x63A950: the DEFAULT_COLOUR re-read).
    if (p == MenuPage::NewGame || p == MenuPage::ChangeDetails) {
        place_portrait();
        refresh_colour();
    }
}

void MenuScreen::to_page(MenuPage p) {
    // The swap is deferred to the runner's at-black window.
    transitions_.begin(10, [this, p] { to_page_now(p); });
}

// ESC/Cancel follow the original parent-page table (0x63C090 @0x63CCC8):
// Details/Options -> New Game -> Main; Scenarios -> Game Options (page-7
// Cancel -> 0x6372C0, the p6 builder; wave-11 R2
// rider); Short Game/Advanced -> Game Options; Load/HoF/Tutorials -> Main;
// briefing p18 -> Tutorials (K7); Main -> quit.
std::optional<MenuPage> MenuScreen::parent_page() const {
    switch (state.page) {
        case MenuPage::Main: return std::nullopt;
        case MenuPage::ChangeDetails:
        case MenuPage::GameOptions: return MenuPage::NewGame;
        case MenuPage::Scenarios:
        case MenuPage::ShortGame:
        case MenuPage::AdvancedOptions: return MenuPage::GameOptions;
        case MenuPage::Briefing: return MenuPage::Tutorials;
        default: return MenuPage::Main;
    }
}

// Cancel-restore (H8/I7): leaving Short Game / Advanced Options through
// Cancel or ESC restores the page-entry snapshot AND re-persists the
// restored group (the original's 0x647840-style backup blob semantics).
void MenuScreen::cancel_restore() {
    MenuState& m = state;
    Settings& settings = app_.settings;
    if (m.page == MenuPage::Briefing) {
        // Leaving the slideshow (Cancel or ESC): the narration voice dies
        // with the page (retail releases the voice handle when the page is
        // torn down).
        audio_.voice_stop();
    }
    if (m.page == MenuPage::ShortGame) {
        m.gametype = m.bk_gametype;
        m.sg_power = m.bk_sg_power;
        m.sg_wealth = m.bk_sg_wealth;
        m.sg_territory = m.bk_sg_territory;
        settings.set_int("DEFAULT_GAMETYPE", m.gametype);
        settings.set_int("DEFAULT_SGPOWER", m.sg_power);
        settings.set_int("DEFAULT_SGWEALTH", m.sg_wealth);
        settings.set_int("DEFAULT_SGTERRITORY", m.sg_territory);
    } else if (m.page == MenuPage::AdvancedOptions) {
        m.opt_sound = m.bk_sound;
        m.opt_cd = m.bk_cd;
        m.opt_mouse_rev = m.bk_mouse;
        settings.set_int("SP_SOUND", m.opt_sound ? 1 : 0);
        settings.set_int("SP_CD", m.opt_cd ? 1 : 0);
        settings.set_int("SP_MOUSE", m.opt_mouse_rev ? 1 : 0);
        // Cancel unwinds a live vsync flip too.
        m.opt_vsync = m.bk_vsync;
        settings.set_int("SP_VSYNC", m.opt_vsync ? 1 : 0);
        if (window_) window_->set_vsync(m.opt_vsync);
        audio_.set_sfx_enabled(m.opt_sound);
        if (!m.opt_cd) audio_.stop_music();
    } else if (m.page == MenuPage::ChangeDetails) {
        // R1 (E16) = fe_RestoreIdentity 0x647710: the whole identity blob
        // back to page entry (+0xE98 -> +0x9FC: names, gender, ethnic,
        // head, parts, colour, the per-gender head mirrors — the variant
        // counters sit outside the blob and keep their values), then
        // re-persist EXACTLY what 0x647710 writes: DEFAULT_GENDER / HEAD /
        // HAIR / EYES / NOSE / MOUTH + the three names. DEFAULT_COLOUR is
        // not among them and the New Game build re-reads it from the store
        // (0x63A950 via to_page_now) — so a colour picked on page 5
        // survives Cancel, as in retail (verify-first finding: the
        // recode's E16 restore had re-persisted the colour).
        m.first = m.bk_first;
        m.nick = m.bk_nick;
        m.last = m.bk_last;
        m.colour = m.bk_colour;
        m.gender = m.bk_gender;
        m.ethnic = m.bk_ethnic;
        m.head_id = m.bk_head;
        m.hair = m.bk_hair;
        m.eyes = m.bk_eyes;
        m.nose = m.bk_nose;
        m.mouth = m.bk_mouth;
        m.head_m = m.bk_head_m;
        m.head_f = m.bk_head_f;
        settings.set_int("DEFAULT_GENDER", m.gender);
        settings.set_int("DEFAULT_HEAD", static_cast<int>(m.head_id));
        settings.set_int("DEFAULT_HAIR", m.hair);
        settings.set_int("DEFAULT_EYES", m.eyes);
        settings.set_int("DEFAULT_NOSE", m.nose);
        settings.set_int("DEFAULT_MOUTH", m.mouth);
        settings.set_str("DEFAULT_FIRSTNAME", m.first);
        settings.set_str("DEFAULT_NICKNAME", m.nick);
        settings.set_str("DEFAULT_SECONDNAME", m.last);
        if (hooks.leader_female) hooks.leader_female(m.gender != 0);
    } else if (m.page == MenuPage::GameOptions) {
        // R2: the whole options blob back to page entry (incl.
        // gametype + Short Game targets — the original restored all ten
        // DEFAULT_* keys from the backup).
        m.economy = m.bk_economy;
        m.opponents = m.bk_opponents;
        m.money = m.bk_money;
        m.hoods = m.bk_hoods;
        m.businesses = m.bk_businesses;
        m.gametype = m.bk_go_gametype;
        m.sg_power = m.bk_go_sg_power;
        m.sg_wealth = m.bk_go_sg_wealth;
        m.sg_territory = m.bk_go_sg_territory;
        settings.set_int("DEFAULT_ECONOMY", m.economy);
        settings.set_int("DEFAULT_OPPONENTS", m.opponents);
        settings.set_int("DEFAULT_MONEY", m.money);
        settings.set_int("DEFAULT_HOODS", m.hoods);
        settings.set_int("DEFAULT_TERRITORY", m.businesses);
        settings.set_int("DEFAULT_GAMETYPE", m.gametype);
        settings.set_int("DEFAULT_SGPOWER", m.sg_power);
        settings.set_int("DEFAULT_SGWEALTH", m.sg_wealth);
        settings.set_int("DEFAULT_SGTERRITORY", m.sg_territory);
        // The resolution cycler + window-mode toggle applied LIVE; Cancel
        // puts both back to page entry (and re-persists) like the rest of
        // the blob. Mode FIRST — the size restore is a windowed operation
        // (apply_resolution no-ops while fullscreen by design), and
        // width()/height() only read the windowed client after the mode
        // settled.
        if (display_.fullscreen != m.bk_win_fs) apply_window_mode(m.bk_win_fs);
        if (window_ && !m.bk_win_fs && m.bk_res_w >= 640 &&
            m.bk_res_h >= 480 &&
            (window_->width() != m.bk_res_w ||
             window_->height() != m.bk_res_h))
            apply_resolution(m.bk_res_w, m.bk_res_h);
    }
}

// Slider value application (shared by press + drag): maps a mouse x onto
// the widget's range and updates the backing field. The store write
// happens on release only (one ini write per adjust).
void MenuScreen::slider_apply(const MenuWidget& w, float mx2) {
    const float t01 = std::clamp(
        (mx2 - w.rect.x) / std::max(1.0f, static_cast<float>(w.rect.w)),
        0.0f, 1.0f);
    const int pos =
        w.s_min + static_cast<int>(t01 * (w.s_max - w.s_min) + 0.5f);
    switch (w.id) {
        case kIdSlMoney: state.money = pos * 100; break;
        case kIdSlHoods: state.hoods = pos; break;
        case kIdSlBiz: state.businesses = pos; break;
        case kIdSlSgPower: state.sg_power = pos; break;
        case kIdSlSgWealth: state.sg_wealth = pos * 100; break;
        case kIdSlSgTerr: state.sg_territory = pos; break;
        default: break;
    }
}

float MenuScreen::face_label_scale(const MenuWidget& w) const {
    const PageSpace ps = canvas_space(fb_w_, fb_h_);
    float bs = ps.s;
    const auto& ui_font = app_.assets.ui_font;
    if (!ui_font) return bs;
    const int avail = w.rect.w - std::max(2, ps.W(6));
    const int need = ui_font->text_width(w.label, bs);
    if (need > avail && need > 0)
        bs *= static_cast<float>(avail) / static_cast<float>(need);
    return bs;
}

float MenuScreen::label_scale(const MenuWidget& w) const {
    // The Opponents row's four 64x16 toggles share ONE
    // label scale. Retail paints every owner-draw label in the one menu
    // font (0x642E40 over the 0x6372C0 row, 64x16 at y=324), so the four
    // labels always read the same size; the per-face fit alone shrank
    // "Aggressive" below its neighbours. The row takes its smallest fit.
    if (w.id < kIdOpp0 || w.id > kIdOpp3) return face_label_scale(w);
    float s = canvas_space(fb_w_, fb_h_).s;
    for (const MenuWidget& o : items_)
        if (o.id >= kIdOpp0 && o.id <= kIdOpp3)
            s = std::min(s, face_label_scale(o));
    return s;
}

WidgetRect MenuScreen::scroll_thumb(const MenuWidget& t) const {
    const int total = std::max(1, t.s_max + t.s_page);   // the row count
    const int th = std::clamp(t.rect.h * t.s_page / total,
                              std::max(4, t.rect.w / 2), t.rect.h);
    const int span = t.rect.h - th;
    const int ty = t.rect.y + (t.s_max > 0 ? span * t.s_pos / t.s_max : 0);
    return WidgetRect{t.rect.x, ty, t.rect.w, th};
}

void MenuScreen::scroll_drag(const MenuWidget& t, float my) {
    const WidgetRect th = scroll_thumb(t);
    const int span = t.rect.h - th.h;
    if (span <= 0 || t.s_max <= 0) return;
    const float f = (my - state.drag_grab - static_cast<float>(t.rect.y)) /
                    static_cast<float>(span);
    state.scroll = std::clamp(
        static_cast<int>(std::floor(f * static_cast<float>(t.s_max) + 0.5f)),
        0, t.s_max);
}

void MenuScreen::slider_persist(int id) {
    Settings& settings = app_.settings;
    switch (id) {
        case kIdSlMoney: settings.set_int("DEFAULT_MONEY", state.money); break;
        case kIdSlHoods: settings.set_int("DEFAULT_HOODS", state.hoods); break;
        case kIdSlBiz:
            settings.set_int("DEFAULT_TERRITORY", state.businesses);
            break;
        case kIdSlSgPower:
            settings.set_int("DEFAULT_SGPOWER", state.sg_power);
            break;
        case kIdSlSgWealth:
            settings.set_int("DEFAULT_SGWEALTH", state.sg_wealth);
            break;
        case kIdSlSgTerr:
            settings.set_int("DEFAULT_SGTERRITORY", state.sg_territory);
            break;
        default: break;
    }
}

void MenuScreen::update(FrameContext& fc, const platform::InputFrame& in) {
    MenuState& m = state;
    Settings& settings = app_.settings;
    if (in.escape) {
        const auto p = parent_page();
        if (!p) {
            // ESC-pause adjudication (features obs-2, FLIPPED):
            // with a session live, the Main page IS the pause overlay —
            // ESC closes it back to the game (the Continue resume),
            // matching the ESC-toggles-pause convention and every other
            // recode overlay. (retail-exact, 2026-11-04): the COLD
            // main menu ignores ESC — retail's menu page proc 0x63C090 reads
            // no Escape key and has no quit confirm (the recode's "ESC on
            // Main asks first" plate is gone with it).
            if (session_live_) {
                transitions_.begin(10, [this] {
                    if (hooks.resume) hooks.resume(true);
                });
            }
        } else {
            cancel_restore();
            to_page(*p);
        }
    }
    // Edit-field text input (Change Details page; original: Win32 EDIT
    // controls, char[14] backing fields). Edits persist on every change
    // (the EN_CHANGE registry write, §A.8 name keys).
    if (m.focus_id != 0) {
        std::string* target = nullptr;
        const char* skey = nullptr;
        if (m.focus_id == kIdEditFirst) {
            target = &m.first;
            skey = "DEFAULT_FIRSTNAME";
        }
        if (m.focus_id == kIdEditNick) {
            target = &m.nick;
            skey = "DEFAULT_NICKNAME";
        }
        if (m.focus_id == kIdEditLast) {
            target = &m.last;
            skey = "DEFAULT_SECONDNAME";
        }
        if (target) {
            // Edits happen AT the caret (insert/backspace), not
            // append/pop at the tail. The index re-clamps first -
            // Cancel-restore can shrink the string under a live caret.
            int cp = std::clamp(m.caret_pos, 0,
                                static_cast<int>(target->size()));
            bool changed = false;
            // The typed text is UTF-8; the fields hold the ANSI
            // (Latin-1) bytes the retail EDIT controls took — U+00C0..
            // U+00FF fold to one byte, anything else is refused, then the
            // 0x642230 allow string and the 13-char limit apply.
            for (std::size_t ti = 0; ti < in.text.size(); ++ti) {
                unsigned char ch = static_cast<unsigned char>(in.text[ti]);
                if (ch >= 0x80) {
                    const unsigned char lead = ch;
                    std::size_t extra = (lead & 0xE0) == 0xC0   ? 1
                                        : (lead & 0xF0) == 0xE0 ? 2
                                        : (lead & 0xF8) == 0xF0 ? 3
                                                                : 0;
                    if (lead == 0xC3 && ti + 1 < in.text.size())
                        ch = static_cast<unsigned char>(
                            0xC0 | (static_cast<unsigned char>(in.text[ti + 1]) & 0x3F));
                    else
                        ch = 0;   // outside Latin-1: refused
                    ti += extra;
                }
                if (ch != 0 && name_char_allowed(m.focus_id, ch) &&
                    target->size() < kNameMax) {
                    target->insert(static_cast<std::size_t>(cp), 1,
                                   static_cast<char>(ch));
                    ++cp;
                    changed = true;
                }
            }
            if (in.backspace && cp > 0) {
                target->erase(static_cast<std::size_t>(cp - 1), 1);
                --cp;
                changed = true;
            }
            // Arrow-key caret movement (residual): left/right step a
            // glyph, home/end jump - the Win32 EDIT keys the original
            // fields got for free. Text-free, so no EN_CHANGE persistence;
            // the blink restarts solid like on a click/keystroke.
            for (platform::Key k : in.keys) {
                switch (k) {
                    case platform::Key::Left: cp = std::max(0, cp - 1); break;
                    case platform::Key::Right:
                        cp = std::min(static_cast<int>(target->size()),
                                      cp + 1);
                        break;
                    case platform::Key::Home: cp = 0; break;
                    case platform::Key::End:
                        cp = static_cast<int>(target->size());
                        break;
                    default: break;
                }
                m.caret_t = 0.0;
            }
            m.caret_pos = cp;
            if (changed) {
                m.caret_t = 0.0;   // solid while typing
                if (skey) settings.set_str(skey, *target);
            }
            if (in.enter) m.focus_id = 0;
        }
    }
    // Live slider drag (SB_THUMBTRACK); release commits to the store.
    if (m.drag_id != 0) {
        if (!in.lmb_down) {
            slider_persist(m.drag_id);
            m.drag_id = 0;
        } else {
            for (const MenuWidget& w : items_) {
                if (w.id != m.drag_id) continue;
                if (w.slider) {
                    slider_apply(w, in.mouse_x);
                    break;
                }
                if (w.scroll_part == 2) {   // Thumb drag
                    scroll_drag(w, in.mouse_y);
                    break;
                }
            }
        }
    }
    if (in.clicked) click(fc, in.click_x, in.click_y);
}

// The click chain: the widget the press landed on (first enabled hit).
void MenuScreen::activate(const MenuWidget& w, float click_x) {
    MenuState& m = state;
    Settings& settings = app_.settings;
    const auto& entries = m.page == MenuPage::Scenarios ? catalog_.scen_entries
                          : m.page == MenuPage::Tutorials
                              ? catalog_.tut_entries
                              : catalog_.load_entries;
    if (w.id == kIdQuit) {
        // (retail-exact, 2026-11-04): Quit quits at once — retail
        // 0x63C090 page 1, the +0x1A0C button: click sound 0x405272, fade
        // step 10 (0x4021AD(10)), pending mode 1 (quit). No confirm; the
        // loop exits at black (R-11).
        transitions_.begin(10, [this] {
            if (hooks.quit) hooks.quit();
        });
    } else if (m.page == MenuPage::Main && w.id == kIdNewGame) {
        to_page(MenuPage::NewGame);
    } else if (m.page == MenuPage::Main && w.id == kIdLoadGame) {
        catalog_.rescan_gocsaves();   // R9: pick up fresh .gocsaves
        to_page(MenuPage::LoadGame);
    } else if (w.id == kIdContinue && m.page == MenuPage::Main) {
        if (session_live_) {
            // A game is in progress (Quit Game): resume it in place - no
            // disk load, same week/camera. R-11: menu fade-out step 10 (the
            // 0x63BD00 pending-start block), then the view re-entry fade-in
            // (step 7 + 2-frame arm) via the runner.
            transitions_.begin(10, [this] {
                if (hooks.resume) hooks.resume(false);
            });
        } else {
            // Cold boot: Continue targets the NEWEST weekly autosave
            // (semantics — the original cold-loads the slot-12
            // file); with none, fall back to the newest original save.
            // R-11: the whole load chain runs at black (retail loads behind
            // the blanked palette); the runner fades into whatever the load
            // produced — the city (step 7 + arm) or the menu + failure
            // status (step 5).
            transitions_.begin(10, [this] {
                if (hooks.continue_cold) hooks.continue_cold();
            });
        }
    } else if (w.id == kIdTutorial && m.page == MenuPage::Main) {
        // Tutorial -> page 11 (dispatcher p1: 0x639D00(0)).
        to_page(MenuPage::Tutorials);
    } else if (w.id == kIdOverview && m.page == MenuPage::Tutorials) {
        // Overview -> page 18 (0x64A0E0(0): the arg is hardcoded 0 ->
        // always deck Tutorial1; only that deck ships). A missing/corrupt
        // page list no-ops with the page unchanged, like the retail bail.
        load_brief_deck();
        if (brief_deck_) {
            // R-11: p18 entry is a normal page transition (builder fade-out
            // 10 / fade-in 5); the slide + narration start at black like
            // the retail build (0x64A0E0 arms +0x11CC then narrates).
            transitions_.begin(10, [this] {
                to_page_now(MenuPage::Briefing);
                brief_show_page(0);
            });
        } else {
            m.status = "OVERVIEW UNAVAILABLE - Tutorials\\Tutorial1.xtx";
            m.status_t = 4.0;
            cues_.play(UiCue::Invalid);
        }
    } else if (w.id == kIdBriefPrev && m.page == MenuPage::Briefing) {
        // R-11: retail slide nav swaps the backdrop QUIET (0x6352F0) and
        // arms ONLY the step-5 fade-in (+0x11CC — 0x5CFD20 blanks to black
        // first), so a slide change is a hard cut to black + fade-in, no
        // ramp out.
        brief_show_page(m.brief_idx - 1);
        transitions_.begin_in(5, 0);
    } else if (w.id == kIdBriefNext && m.page == MenuPage::Briefing) {
        // Next past the last slide returns to the tutorials page (0x63BD00:
        // idx+1 >= count -> 0x639D00(1)).
        if (brief_deck_ &&
            m.brief_idx + 1 >= static_cast<int>(brief_deck_->pages().size())) {
            audio_.voice_stop();
            to_page(MenuPage::Tutorials);
        } else {
            brief_show_page(m.brief_idx + 1);
            transitions_.begin_in(5, 0);   // retail +0x11CC arm
        }
    } else if (w.id == kIdHallOfFame) {
        to_page(MenuPage::HallOfFame);
    } else if (w.id == kIdCredits && m.page == MenuPage::Main) {
        // The credits reel (skippable); silently no-op when the video files
        // are absent. R-11: retail Menu_playCredits fades out step 10
        // before opening the reel AND after it ends (0x649BB0 ->
        // 0x4021AD(10) twice); the reel itself swaps palettes raw (0x5CFA50
        // — no ramp). Mapped: fade-out(10) -> reel at black -> menu
        // fade-in(5).
        transitions_.begin(10, [this] {
            if (hooks.play_video && !hooks.play_video("Video/CUT/CREDITS.SMK"))
                cues_.play(UiCue::Invalid);
        });
    } else if (w.id == kIdChangeDetails) {
        // Change Details (E16): snapshot the identity blob for R1 Cancel
        // (0x63C090 p4: qmemcpy(+0xE98, +0x9FC, 0x54)).
        m.bk_first = m.first;
        m.bk_nick = m.nick;
        m.bk_last = m.last;
        m.bk_colour = m.colour;
        m.bk_gender = m.gender;   // R6
        m.bk_ethnic = m.ethnic;
        m.bk_head = m.head_id;
        m.bk_hair = m.hair;
        m.bk_eyes = m.eyes;
        m.bk_nose = m.nose;
        m.bk_mouth = m.mouth;
        m.bk_head_m = m.head_m;
        m.bk_head_f = m.head_f;
        to_page(MenuPage::ChangeDetails);
    } else if (w.id == kIdGameOptions && m.page == MenuPage::NewGame) {
        // Game Options: snapshot for R2 Cancel — the whole options
        // blob incl. the Short Game targets reachable through this page.
        m.bk_economy = m.economy;
        m.bk_opponents = m.opponents;
        m.bk_money = m.money;
        m.bk_hoods = m.hoods;
        m.bk_businesses = m.businesses;
        m.bk_go_gametype = m.gametype;
        m.bk_go_sg_power = m.sg_power;
        m.bk_go_sg_wealth = m.sg_wealth;
        m.bk_go_sg_territory = m.sg_territory;
        // The size snapshot is the WINDOWED size: entered fullscreen, the
        // live client reads desktop-sized — snapshot the persisted windowed
        // pair instead so a toggle-then-Cancel restores the real geometry.
        m.bk_win_fs = display_.fullscreen;
        m.bk_res_w = display_.fullscreen
                         ? settings.get_int("DEFAULT_SCREENRES", 0)
                         : (window_ ? window_->width() : 0);
        m.bk_res_h = display_.fullscreen
                         ? settings.get_int("DEFAULT_SCREENRESH", 0)
                         : (window_ ? window_->height() : 0);
        to_page(MenuPage::GameOptions);
    } else if (w.id == kIdGameOptions && m.page == MenuPage::GameOptions) {
        // Advanced Options: snapshot for I7 Cancel.
        m.bk_sound = m.opt_sound;
        m.bk_cd = m.opt_cd;
        m.bk_mouse = m.opt_mouse_rev;
        m.bk_vsync = m.opt_vsync;
        to_page(MenuPage::AdvancedOptions);
    } else if (w.id == kIdNewGame && m.page == MenuPage::GameOptions) {
        // Normal: back to the full-length game type.
        m.gametype = 0;
        settings.set_int("DEFAULT_GAMETYPE", 0);
    } else if (w.id == kIdContinue && m.page == MenuPage::GameOptions) {
        to_page(MenuPage::Scenarios);   // p6 -> p7
    } else if (w.id == kIdLoadGame && m.page == MenuPage::GameOptions) {
        // Short Game: snapshot for H8 Cancel.
        m.bk_gametype = m.gametype;
        m.bk_sg_power = m.sg_power;
        m.bk_sg_wealth = m.sg_wealth;
        m.bk_sg_territory = m.sg_territory;
        to_page(MenuPage::ShortGame);
    } else if (w.id == kIdSgPower || w.id == kIdSgWealth ||
               w.id == kIdSgTerritory) {
        // Win-type radio (H2): Power=3, Wealth=2, Territory=1.
        m.gametype = w.id == kIdSgPower ? 3 : w.id == kIdSgWealth ? 2 : 1;
        settings.set_int("DEFAULT_GAMETYPE", m.gametype);
    } else if (w.id == kIdTogSound) {
        m.opt_sound = !m.opt_sound;
        settings.set_int("SP_SOUND", m.opt_sound ? 1 : 0);
        audio_.set_sfx_enabled(m.opt_sound);
    } else if (w.id == kIdTogCd) {
        m.opt_cd = !m.opt_cd;
        settings.set_int("SP_CD", m.opt_cd ? 1 : 0);
        if (!m.opt_cd) audio_.stop_music();
    } else if (w.id == kIdTogVsync) {
        // Live toggle — tick art flips + present pacing changes on
        // the spot (SP_VSYNC persists).
        m.opt_vsync = !m.opt_vsync;
        settings.set_int("SP_VSYNC", m.opt_vsync ? 1 : 0);
        if (window_) window_->set_vsync(m.opt_vsync);
    } else if (w.id == kIdTogMouse) {
        m.opt_mouse_rev = !m.opt_mouse_rev;
        settings.set_int("SP_MOUSE", m.opt_mouse_rev ? 1 : 0);
    } else if (w.id == kIdHofNext) {
        // Next Best <-> Top Gangsters (pages 2/3). R-11: retail HoF1/HoF2
        // are separate dispatcher pages (builders 0x638810/0x638D50) — a
        // full backdrop swap, so it fades like any page transition.
        transitions_.begin(10, [this] {
            state.hof_page = state.hof_page == 0 ? 1 : 0;
        });
    } else if (w.id == kIdHofClear) {
        m.hof_clear = true;   // are-you-sure row
    } else if (w.id == kIdHofYes) {
        // Clear: rewrite the DefaultHST seeds + reload (0x63C090 pages 2/3
        // Yes path -> 0x646FA0).
        if (!hooks.hof_clear || !hooks.hof_clear())
            cues_.play(UiCue::Invalid);
        m.hof_clear = false;
    } else if (w.id == kIdHofNo) {
        m.hof_clear = false;
    } else if (w.slider) {
        // Press on the track: jump the thumb + start a drag.
        slider_apply(w, click_x);
        m.drag_id = w.id;
    } else if (w.id == kIdEditFirst || w.id == kIdEditNick ||
               w.id == kIdEditLast) {
        m.focus_id = w.id;
        // Click-to-position: nearest glyph boundary to the click x
        // (text draws at field x+4).
        int cp = 0;
        const auto& ui_font = app_.assets.ui_font;
        if (ui_font && w.edit_text) {
            const std::string& et = *w.edit_text;
            const float es = canvas_space(fb_w_, fb_h_).s;
            const float rel = click_x - (w.rect.x + 4);
            float best = std::abs(rel);
            for (int i = 1; i <= static_cast<int>(et.size()); ++i) {
                const float d = std::abs(
                    rel - ui_font->text_width(
                              et.substr(0, static_cast<std::size_t>(i)), es));
                if (d <= best) { best = d; cp = i; }
            }
        }
        m.caret_pos = cp;
        m.caret_t = 0.0;   // solid on placement
    } else if (w.id >= kIdSwatch0 && w.id <= kIdSwatch3) {
        m.colour = w.id - kIdSwatch0;
        settings.set_int("DEFAULT_COLOUR", m.colour);
    } else if (w.id == kIdHeadPrev || w.id == kIdHeadNext) {
        // (E5): head ◄ / ► (+0x1A74 / +0x1A78) — the retail cycler
        // writes DEFAULT_HEAD, re-saves the parts from the active variant
        // counter (0x6475D0) and places the portrait (0x63A7F0).
        const std::uint32_t v =
            cycle_head(m.head_id, m.gender != 0, male_count_,
                       w.id == kIdHeadPrev ? -1 : 1);
        settings.set_int("DEFAULT_HEAD", static_cast<int>(v));
        save_face_parts();
        place_portrait();
    } else if (w.id == kIdVarPrev || w.id == kIdVarNext) {
        // (E6/E8): variant ◄ / ► (+0x1A7C / +0x1A80) step the ACTIVE
        // gender's counter, clamped 0..999 (no wrap), then 0x6475D0 +
        // 0x63A7F0.
        int& c = variant_counter();
        if (w.id == kIdVarPrev) {
            if (c > 0) --c;
        } else if (c < 999) {
            ++c;
        }
        save_face_parts();
        place_portrait();
    } else if (w.id == kIdTogGender) {
        // R6 (E4) at the retail order (+0x1A70): flip the identity bit,
        // write DEFAULT_GENDER and DEFAULT_HEAD = the NEW gender's head
        // mirror (+0xA48 / +0xA4C), re-save the parts from the new
        // gender's variant counter (0x6475D0), place the portrait (which
        // re-reads the identity and mirrors its head).
        m.gender = m.gender != 0 ? 0 : 1;
        settings.set_int("DEFAULT_GENDER", m.gender);
        settings.set_int("DEFAULT_HEAD",
                         static_cast<int>(m.gender != 0 ? m.head_f
                                                        : m.head_m));
        save_face_parts();
        place_portrait();
        // A-01: the leader's voice set follows the bit.
        if (hooks.leader_female) hooks.leader_female(m.gender != 0);
    } else if (w.id == kIdResPrev || w.id == kIdResNext) {
        // Screen Resolution cycler (the retail F7 row): step through the
        // display-filtered list and apply LIVE (windowed resize,
        // re-centred, persisted). A custom (dragged) size steps to its
        // area-nearest list neighbour instead of snapping arbitrarily.
        if (window_) display_.rebuild(*window_);   // display may have changed
        const auto& res_modes = display_.modes;
        if (window_ && !window_->headless() && !res_modes.empty()) {
            const int cw = window_->width();
            const int ch = window_->height();
            const long long ca = static_cast<long long>(cw) * ch;
            const int n = static_cast<int>(res_modes.size());
            const auto area = [&](int i) {
                return static_cast<long long>(
                           res_modes[static_cast<std::size_t>(i)].first) *
                       res_modes[static_cast<std::size_t>(i)].second;
            };
            int idx = -1;
            for (int i = 0; i < n; ++i)
                if (res_modes[static_cast<std::size_t>(i)].first == cw &&
                    res_modes[static_cast<std::size_t>(i)].second == ch)
                    idx = i;
            int pick = -1;
            if (idx >= 0) {
                pick = (idx + (w.id == kIdResNext ? 1 : n - 1)) % n;
            } else if (w.id == kIdResNext) {
                for (int i = 0; i < n && pick < 0; ++i)
                    if (area(i) > ca) pick = i;
                if (pick < 0) pick = 0;   // wrap
            } else {
                for (int i = n - 1; i >= 0 && pick < 0; --i)
                    if (area(i) < ca) pick = i;
                if (pick < 0) pick = n - 1;   // wrap
            }
            apply_resolution(res_modes[static_cast<std::size_t>(pick)].first,
                             res_modes[static_cast<std::size_t>(pick)].second);
        }
    } else if (w.id == kIdWinMode) {
        // Window-mode toggle (radio-style: selected art = borderless
        // fullscreen on). Applies LIVE like the cycler; Cancel restores via
        // the bk_win_fs blob.
        apply_window_mode(!display_.fullscreen);
    } else if (w.id >= kIdEcoWeak && w.id <= kIdEcoStrong) {
        m.economy = w.id - kIdEcoWeak;
        settings.set_int("DEFAULT_ECONOMY", m.economy);
    } else if (w.id >= kIdOpp0 && w.id <= kIdOpp3) {
        m.opponents = w.id - kIdOpp0;
        settings.set_int("DEFAULT_OPPONENTS", m.opponents);
    } else if (w.id == kIdRestoreDefaults &&
               m.page == MenuPage::AdvancedOptions) {
        // I7: sound/cd/vsync/mmx ON, mouse reversal OFF (the
        // mixer is the in-game Volume panel's, not this page's).
        m.opt_sound = true;
        m.opt_cd = true;
        m.opt_mouse_rev = false;
        m.opt_vsync = true;
        settings.set_int("SP_SOUND", 1);
        settings.set_int("SP_CD", 1);
        settings.set_int("SP_MOUSE", 0);
        settings.set_int("SP_VSYNC", 1);
        audio_.set_sfx_enabled(true);
        if (window_) window_->set_vsync(true);
    } else if (w.id == kIdRestoreDefaults) {
        // F12: eco Normal, opponents RANDOM (3), sliders $6000/6/1,
        // gametype 0 — the original's exact set.
        m.economy = 1;
        m.opponents = 3;
        m.money = 6000;
        m.hoods = 6;
        m.businesses = 1;
        m.gametype = 0;
        settings.set_int("DEFAULT_ECONOMY", 1);
        settings.set_int("DEFAULT_OPPONENTS", 3);
        settings.set_int("DEFAULT_MONEY", 6000);
        settings.set_int("DEFAULT_HOODS", 6);
        settings.set_int("DEFAULT_TERRITORY", 1);
        settings.set_int("DEFAULT_GAMETYPE", 0);
    } else if (w.id == kIdPageCancel) {
        cancel_restore();
        const auto p = parent_page();
        to_page(p ? *p : MenuPage::Main);
    } else if (w.scroll_part != 0) {
        // The listbox scrollbar (the Win32 SB_* semantics) — the
        // arrows step one row, the track pages by the visible rows on the
        // thumb's side, a press on the thumb starts the drag.
        const int max_top =
            std::max(0, static_cast<int>(entries.size()) - kListRows);
        if (w.scroll_part < 0) {
            m.scroll = std::max(0, m.scroll - 1);
        } else if (w.scroll_part == 1) {
            m.scroll = std::min(max_top, m.scroll + 1);
        } else {
            const WidgetRect th = scroll_thumb(w);
            if (click_y_ < static_cast<float>(th.y)) {
                m.scroll = std::max(0, m.scroll - kListRows);
            } else if (click_y_ >= static_cast<float>(th.y + th.h)) {
                m.scroll = std::min(max_top, m.scroll + kListRows);
            } else {
                m.drag_id = w.id;
                m.drag_grab = click_y_ - static_cast<float>(th.y);
            }
        }
    } else if (w.id == kIdPagePrimary) {
        if (m.page == MenuPage::NewGame) {
            // Retail "4 ──Start Game──► start mode 2" (§A.4) — the button
            // LAUNCHES a new generated-city game
            // directly with the New Game page's settings; it never detoured
            // through the scenario list (page 7 is reached via Game Options
            // ── Scenarios). Same R-11 session-start fade as every other
            // start.
            transitions_.begin(10, [this] {
                if (hooks.start) hooks.start(kGeneratedCityPick);
            });
        } else if (m.page == MenuPage::ChangeDetails ||
                   m.page == MenuPage::GameOptions) {
            to_page(MenuPage::NewGame);   // OK
        } else if (m.page == MenuPage::ShortGame ||
                   m.page == MenuPage::AdvancedOptions) {
            to_page(MenuPage::GameOptions);   // OK keeps edits
        } else if (m.sel >= 0 && m.sel < static_cast<int>(entries.size())) {
            // R-11: session start = menu fade-out step 10 (0x63BD00
            // pending-start), load at black, view fade-in step 7 + 2-frame
            // arm via the runner.
            const std::string pick = entries[static_cast<std::size_t>(m.sel)];
            transitions_.begin(10, [this, pick] {
                if (hooks.start) hooks.start(pick);
            });
        }
    } else if (w.id >= kIdListBase) {
        const int i = w.id - kIdListBase;
        if (m.sel == i) {   // double-pick = activate
            const std::string pick = entries[static_cast<std::size_t>(i)];
            // Only what the page's Load Game button would load - it
            // greys for an original slot whose container does not read
            // (robustness obs-1), and the row's second press went round it.
            if (m.page == MenuPage::LoadGame && pick.rfind("save:", 0) == 0 &&
                !catalog_.retail_peek(pick).ok)
                return;
            transitions_.begin(10, [this, pick] {
                if (hooks.start) hooks.start(pick);
            });
        } else {
            m.sel = i;
        }
    }
}

// ---- paint --------------------------------------------------------------------

void MenuScreen::draw(FrameContext& fc) {
    present::Framebuffer& mfb = fc.fb;
    const MenuState& ms = state;
    const AppAssets& as = app_.assets;
    const auto& ui_font = as.ui_font;
    const auto& menu_buttons = as.menu_buttons;
    const auto& heads_cat = as.heads_cat;
    mfb.clear(kMenuBg);
    const PageSpace ps = canvas_space(mfb.w, mfb.h);
    const assets::Bmp8* bg = as.menu_bmp ? &*as.menu_bmp : nullptr;
    if (ms.page == MenuPage::Scenarios && as.page_scen_bmp) bg = &*as.page_scen_bmp;
    if (ms.page == MenuPage::LoadGame && as.page_load_bmp) bg = &*as.page_load_bmp;
    if (ms.page == MenuPage::HallOfFame)
        bg = ms.hof_page == 1 && as.page_hof2_bmp ? &*as.page_hof2_bmp
             : as.page_hof_bmp                    ? &*as.page_hof_bmp
                                                  : bg;
    if (ms.page == MenuPage::NewGame && as.page_new_bmp) bg = &*as.page_new_bmp;
    if (ms.page == MenuPage::ChangeDetails && as.page_details_bmp)
        bg = &*as.page_details_bmp;
    if (ms.page == MenuPage::GameOptions && as.page_options_bmp)
        bg = &*as.page_options_bmp;
    if (ms.page == MenuPage::ShortGame && as.page_short_bmp)
        bg = &*as.page_short_bmp;
    if (ms.page == MenuPage::AdvancedOptions && as.page_adv_bmp)
        bg = &*as.page_adv_bmp;
    if (ms.page == MenuPage::Tutorials && as.page_tut_bmp)
        bg = &*as.page_tut_bmp;
    if (ms.page == MenuPage::Briefing)
        // p18: the slide IS the page (0x6352F0 repal backdrop); a missing
        // slide leaves the cleared background — no page art.
        bg = brief_slide_bmp_ ? &*brief_slide_bmp_ : nullptr;
    if (bg)
        draw_tile_scaled(mfb, bg->image, ps.X(0), ps.Y(0), ps.W(640), ps.W(480));

    // Text scale tracks the page scale exactly (original text was authored
    // for 640x480). Fractional scales matter: snapping to the nearest
    // integer made labels ~33% oversized at e.g. 1280x720 (1.5 -> 2).
    const float ts = ps.s;

    // Version tag at (10,10), where the original drew its white "V1.4": the
    // recode shows its own version instead (the project version, CMakeLists.txt).
    // Suppressed on the briefing slideshow — retail page 18 is a bare
    // full-screen slide (the label is a page-1 control).
    if (ui_font && ms.page != MenuPage::Briefing) {
        ui_font->draw(mfb, ps.X(10), ps.Y(10), "OPENGANGSTERS V" GOC_VERSION_STRING, kWhite, ts);
    }
    // Recode credit in the title page's footer (not in the original; the
    // user asked for it). Title page only, so the other pages stay as retail.
    if (ui_font && ms.page == MenuPage::Main) {
        const int sh = std::max(1, ps.W(1));   // dark shadow: the art is busy here
        ui_font->draw_centred(mfb, ps.X(320) + sh, ps.Y(468) + sh, "OpenGangsters by KeenAsGreen",
                              Rgba{0, 0, 0, 255}, ts);
        ui_font->draw_centred(mfb, ps.X(320), ps.Y(468), "OpenGangsters by KeenAsGreen",
                              Rgba{215, 215, 215, 255}, ts);
    }
    // UX8-06: the Overview deck is a retail-faithful dead-end while the
    // narration drains (0x63BD00 builds Previous/Cancel/Next only when the
    // voice handle stops — re-verified from the export this wave; no widget
    // exists before that). DOCUMENTED DEVIATION: the recode teaches the one
    // live exit in the button berth so a new player is never trapped on
    // the logo slide.
    if (ui_font && ms.page == MenuPage::Briefing && !ms.brief_armed)
        ui_font->draw_centred(
            mfb, ps.X(320), ps.Y(446),
            "ESC TO EXIT - CONTROLS APPEAR WHEN THE NARRATION ENDS",
            Rgba{200, 200, 200, 255}, ts);

    // Static labels (the original creates these as label controls; rects
    // from menu_rects.tsv, centred in their strips).
    if (ui_font) {
        const auto label = [&](int x, int y, int w, const std::string& t) {
            ui_font->draw_centred(mfb, ps.X(x + w / 2), ps.Y(y), t, kWhite, ts);
        };
        // Settings-summary statics (original 0x63AC90 builds the same text
        // for every call site: page 4 draws it at (64,200), pages 6/8/9 at
        // (64,78)). R4 re-landed page 4 only; menus P2-2: Game
        // Options shows it in the framed top panel.
        const auto draw_summary = [&](int sx, int sy) {
            static const char* kEcoName[3] = {"Weak", "Normal", "Strong"};
            const char* kind = ms.gametype == 1   ? "short territory"
                               : ms.gametype == 2 ? "short wealth"
                               : ms.gametype == 3 ? "short power"
                                                  : "normal length";
            const auto line = [&](int row, const std::string& t) {
                ui_font->draw(mfb, ps.X(sx), ps.Y(sy + 17 * row), t, kWhite,
                              ts);
            };
            line(0, std::string("You are about to play a ") + kind + " game.");
            line(2, "Screen Resolution = " + display_.label(res_w(mfb.w), res_h(mfb.h)));
            line(3, std::string("Economy = ") +
                        kEcoName[static_cast<std::size_t>(
                            std::clamp(ms.economy, 0, 2))]);
            line(4, std::string("Opponents = ") +
                        kOpponentNames[static_cast<std::size_t>(
                            std::clamp(ms.opponents, 0, 3))]);
        };
        // menus P2-4: the Scenarios/Load lists get the original's dark
        // listbox plaque inside the page art's metal frame (inner rect
        // measured off the BMPs: x 64..575, y 38..208) - rows previously
        // drew straight on the busy art and row 0 cut the top border.
        if (ms.page == MenuPage::Scenarios || ms.page == MenuPage::LoadGame ||
            ms.page == MenuPage::Tutorials) {
            fill_rect_alpha(mfb, ps.X(62), ps.Y(38), ps.W(404), ps.W(136),
                            Rgba{10, 12, 10, 255}, 205);
            outline_rect(mfb, ps.X(62), ps.Y(38), ps.W(404), ps.W(136),
                         std::max(1, ps.W(1)), Rgba{74, 76, 70, 255});
        }
        if (ms.page == MenuPage::NewGame) {
            // (D2/D5): the builder's berths 0x636C60 — the "Gang
            // Leader" label static at (220,20,200,20) and placePortrait
            // (288,40) below it (the recode had lifted the label to y=6
            // because its portrait sat at y=28 and covered it).
            label(220, 20, 200, "Gang Leader");
            const std::string full = ms.first + " \"" + ms.nick + "\" " + ms.last;
            label(180, 112, 280, full);
            if (const assets::Sprite* pt = leader_portrait())
                draw_sprite_scaled(mfb, *pt, ps.X(288), ps.Y(40), ps.W(64),
                                   ps.W(64));
            // R4 (D7): the settings-summary statics in the centre panel
            // ("You are about to play..." + the value lines at 64,200).
            draw_summary(64, 200);
        } else if (ms.page == MenuPage::Scenarios ||
                   ms.page == MenuPage::Tutorials) {
            // R5 K3: the manifest's bracketed description for the
            // selected row, at the original (64,226,512,128) panel (page
            // 11's sel-change desc uses the same rect family). :
            // the page titles are label statics at (124,20,392,16) —
            // "Scenarios" 0x638550 L26, "Tutorials" 0x639D00 L53.
            if (ms.page == MenuPage::Tutorials)
                label(124, 20, 392, "Tutorials");   // 0x639D00 static
            else
                label(124, 20, 392, "Scenarios");   // 0x638550 static
            std::string desc;
            if (ms.page == MenuPage::Tutorials) {
                if (ms.sel >= 0 &&
                    ms.sel < static_cast<int>(catalog_.tut_entries.size()) &&
                    catalog_.tut_manifest) {
                    if (const data::ScenarioEntry* te =
                            catalog_.tut_manifest->by_stem(
                                catalog_.tut_entries[static_cast<std::size_t>(
                                                         ms.sel)]
                                    .substr(9)))
                        desc = te->description;
                }
            } else if (ms.sel >= 0 &&
                       ms.sel < static_cast<int>(catalog_.scen_entries.size())) {
                // Authored scenarios only (wave-11 R2: the generated-city
                // start is the New Game page's Start Game button, never a
                // list row).
                if (catalog_.manifest) {
                    if (const data::ScenarioEntry* me =
                            catalog_.manifest->by_stem(
                                catalog_.scen_entries[static_cast<std::size_t>(
                                    ms.sel)]))
                        desc = me->description;
                }
            }
            if (!desc.empty()) {
                // Greedy wrap to the 512-px panel; manifest '\n' hard breaks
                // respected; clipped to the 128-px panel height.
                int row = 0;
                const int max_rows = 9;
                std::string seg;
                const auto flush_wrapped = [&](const std::string& para) {
                    std::string cur;
                    std::istringstream iss(para);
                    std::string word;
                    while (iss >> word && row < max_rows) {
                        const std::string trial =
                            cur.empty() ? word : cur + " " + word;
                        if (!cur.empty() &&
                            ui_font->text_width(trial, ts) > ps.W(512)) {
                            ui_font->draw(mfb, ps.X(64), ps.Y(226 + 14 * row),
                                          cur, kWhite, ts);
                            ++row;
                            cur = word;
                        } else {
                            cur = trial;
                        }
                    }
                    if (!cur.empty() && row < max_rows) {
                        ui_font->draw(mfb, ps.X(64), ps.Y(226 + 14 * row), cur,
                                      kWhite, ts);
                        ++row;
                    }
                };
                for (char dc : desc) {
                    if (dc == '\n') {
                        if (!seg.empty()) flush_wrapped(seg);
                        seg.clear();
                    } else {
                        seg.push_back(dc);
                    }
                }
                if (!seg.empty()) flush_wrapped(seg);
            }
        } else if (ms.page == MenuPage::LoadGame) {
            // The page title static (124,20,392,16), 0x6399B0 L30.
            label(124, 20, 392, "Load Game");
            // Retail-slot metadata for the selected original row (the
            // (64,226,512,128) panel the retail page 10 fills via
            // 0x6495F0). The retail desc showed name+date only; the recode
            // peeks the container (cached, one decompress per slot per page
            // entry) and labels the import contract.
            if (ms.sel >= 0 &&
                ms.sel < static_cast<int>(catalog_.load_entries.size())) {
                const std::string& stem =
                    catalog_.load_entries[static_cast<std::size_t>(ms.sel)];
                if (stem.rfind("save:", 0) == 0) {
                    const data::RetailSaveInfo& ri = catalog_.retail_peek(stem);
                    const auto dline = [&](int row, const std::string& t,
                                           Rgba col) {
                        ui_font->draw(mfb, ps.X(64), ps.Y(226 + 14 * row), t,
                                      col, ts);
                    };
                    if (ri.ok) {
                        char l1[160], l2[160];
                        std::snprintf(l1, sizeof(l1),
                                      "Original 1998 save  -  %s  -  "
                                      "%ux%u blocks",
                                      ri.version.c_str(), ri.width, ri.height);
                        // QA7-04: the container week, 1-based (the ONE week
                        // convention, v0.13.56) — retail autosave stems
                        // equal it by construction ("Week %i" = in-file
                        // week + 1); hand-named/renamed slots
                        // may say anything, so the label states it is the
                        // CONTENT week the session loads at, not an echo of
                        // the filename.
                        std::snprintf(l2, sizeof(l2),
                                      "Loads at week %u  -  %s  -  $%lld  -  "
                                      "%d gangsters",
                                      ri.week + 1, ri.gang_name.c_str(),
                                      static_cast<long long>(ri.gang_cash),
                                      ri.members);
                        dline(0, l1, kWhite);
                        dline(1, l2, kWhite);
                        dline(3,
                              "Loads as an imported session: plays with "
                              "the recode engine and",
                              kGrey);
                        dline(4,
                              "saves forward as recode saves (.gocsave) "
                              "- the original slot is never written.",
                              kGrey);
                    } else {
                        dline(0, "Original 1998 save", kWhite);
                        dline(1,
                              "Slot unreadable (corrupt or foreign "
                              "format) - it will refuse to load.",
                              kGrey);
                    }
                }
            }
        } else if (ms.page == MenuPage::ChangeDetails) {
            label(124, 6, 392, "Gang Leader");
            label(124, 212, 392, "First Name");
            label(124, 252, 392, "Nickname");
            label(124, 294, 392, "Last Name");
            label(124, 344, 392, "Gang Color");
            // Photo at the recovered widget rect (framed by the page art).
            if (const assets::Sprite* pt = leader_portrait())
                draw_sprite_scaled(mfb, *pt, ps.X(288), ps.Y(28), ps.W(64),
                                   ps.W(64));
        } else if (ms.page == MenuPage::GameOptions) {
            label(124, 20, 392, "Game Options");
            // menus P2-2: the framed top panel carries the same summary as
            // New Game (original pages 6/8/9 call site at 64,78).
            draw_summary(64, 78);
            label(32, 222, 268, "Screen Resolution");
            label(32, 264, 268, "Economy");
            label(32, 306, 268, "Opponents");
            // Slider column labels (F5; tsv p6 rects).
            label(390, 222, 200, "Money");
            label(390, 264, 200, "Hoods");
            label(390, 306, 200, "Businesses");
            // Resolution cycler value plaque between the arrows (the slider
            // value-box furniture): the CURRENT client size, tagged
            // (Desktop)/(Custom) by DisplayModes::label.
            fill_rect(mfb, ps.X(94), ps.Y(240), ps.W(140), ps.W(16),
                      Rgba{236, 236, 230, 255});
            outline_rect(mfb, ps.X(94), ps.Y(240), ps.W(140), ps.W(16), 1,
                         Rgba{10, 10, 10, 255});
            {
                const std::string rl = display_.label(res_w(mfb.w), res_h(mfb.h));
                float rs = ts;
                const int avail = ps.W(134);
                const int need = ui_font->text_width(rl, rs);
                if (need > avail && need > 0)
                    rs *= static_cast<float>(avail) / static_cast<float>(need);
                ui_font->draw_centred(
                    mfb, ps.X(164),
                    ps.Y(240) + (ps.W(16) - ui_font->line_height(rs)) / 2, rl,
                    Rgba{10, 10, 10, 255}, rs);
            }
        } else if (ms.page == MenuPage::ShortGame) {
            label(124, 20, 392, "Short Games");
            // Per-type description statics (64,118/225/332,512,30); the
            // selected type renders white, the others grey.
            const auto desc = [&](int y, const std::string& t, bool on) {
                ui_font->draw_centred(mfb, ps.X(64 + 256), ps.Y(y), t,
                                      on ? kWhite : kGrey, ts);
            };
            desc(118,
                 "Be the most powerful Gang Leader in the city after the "
                 "above number of weeks.",
                 ms.gametype == 3);
            desc(225,
                 "Be the first Gang Leader to possess the above value of "
                 "assets.",
                 ms.gametype == 2);
            desc(332,
                 "Be the first Gang Leader to control the above number of "
                 "blocks in the city.",
                 ms.gametype == 1);
        } else if (ms.page == MenuPage::AdvancedOptions) {
            label(124, 20, 392, "Advanced Options");
            // Toggle labels (256,y,200,16); the two inert rows grey.
            const auto tlabel = [&](int y, const std::string& t, bool on) {
                ui_font->draw(mfb, ps.X(256), ps.Y(y + 8), t,
                              on ? kWhite : kGrey, ts);
            };
            tlabel(71, "Enable Sound (Default=ON)", true);
            tlabel(127, "Enable CD (Default=ON)", true);
            // VSYNC is live now; MMX stays the greyed inert row.
            tlabel(183, "Enable Vsync (Default=ON)", true);
            tlabel(239, "Enable MMX (Default=ON)", false);
            tlabel(295, "Mouse Reversal", true);
        }
    }

    // Hall of Fame pages (builders 0x635960 HoF1 / 0x636080 HoF2).
    if (ms.page == MenuPage::HallOfFame && ui_font) {
        const auto hof_portrait = [&](const HofRecord& r, int x, int y) {
            if (!heads_cat) return;
            assets::Appearance a;
            a.head = r.face_bits & 0x3F;
            a.hair = (r.face_bits >> 6) & 3;
            a.eyes = (r.face_bits >> 8) & 7;
            a.nose = (r.face_bits >> 11) & 1;
            a.mouth = (r.face_bits >> 12) & 7;
            a.outfit_class = outfit_for(r.occupation);
            a.seed = r.seed ? r.seed : 1;
            const assets::Sprite pt = heads_cat->compose(a, 64);
            if (pt.w > 0)
                draw_sprite_scaled(mfb, pt, ps.X(x), ps.Y(y), ps.W(64),
                                   ps.W(64));
        };
        // 3-line name block (name / "nick" / last) centred on x+width/2.
        const auto name_block = [&](const HofRecord& r, int x, int y, int w,
                                    Rgba tint) {
            ui_font->draw_centred(mfb, ps.X(x + w / 2), ps.Y(y), r.first,
                                  tint, ts);
            if (!r.nick.empty())
                ui_font->draw_centred(mfb, ps.X(x + w / 2), ps.Y(y + 15),
                                      "\"" + r.nick + "\"", tint, ts);
            if (!r.last.empty())
                ui_font->draw_centred(mfb, ps.X(x + w / 2), ps.Y(y + 30),
                                      r.last, tint, ts);
        };
        if (hof_.empty())
            ui_font->draw_centred(mfb, mfb.w / 2, ps.Y(200), "No entries yet.",
                                  kGrey, ts);
        if (ms.hof_page == 0) {
            // HoF1 podium: records 0-2 at the ORIGINAL spots — photos
            // (288,40)/(128,224)/(448,224), name blocks (256,104)/(96,288)/
            // (416,288), stat statics (208,150)/(45,334)/(368,334) 244x80.
            struct Slot { int px, py, nx, ny, sx, sy; };
            static const Slot kSlots[3] = {{288, 40, 256, 104, 208, 150},
                                           {128, 224, 96, 288, 45, 334},
                                           {448, 224, 416, 288, 368, 334}};
            for (std::size_t i = 0; i < 3 && i < hof_.size(); ++i) {
                const HofRecord& r = hof_[i];
                const Slot& s = kSlots[i];
                const Rgba tint = static_cast<int>(i) == hof_highlight_
                                      ? Rgba{220, 60, 50, 255}
                                      : kWhite;
                hof_portrait(r, s.px, s.py);
                name_block(r, s.nx, s.ny, 128, tint);
                // Stat block: the 0x635960 static text (wealth money-
                // formatted; "Hoods" = the manpower column).
                const auto stat = [&](int row, const char* lbl,
                                      const std::string& v) {
                    ui_font->draw(mfb, ps.X(s.sx), ps.Y(s.sy + 16 * row), lbl,
                                  tint, ts);
                    ui_font->draw(mfb, ps.X(s.sx + 108), ps.Y(s.sy + 16 * row),
                                  v, tint, ts);
                };
                stat(0, "Score:", std::to_string(r.score));
                stat(1, "Territory:", std::to_string(r.territory));
                stat(2, "Wealth:", format_money(r.wealth));
                stat(3, "Hoods:", std::to_string(r.manpower));
            }
        } else {
            // HoF2 "Top Gangsters": records 3-10 in two columns (x=88/392),
            // photo + name block + score per entry.
            ui_font->draw_centred(mfb, ps.X(320), ps.Y(20), "Top Gangsters",
                                  kWhite, ts);
            for (std::size_t e = 0; e < 8; ++e) {
                const std::size_t idx = 3 + e;
                if (idx >= hof_.size()) break;
                const HofRecord& r = hof_[idx];
                // menus P2-3: the page art bakes 70x70 gold frames at
                // x=22/326, y=32+96*row (measured off Hall Of Fame2.bmp;
                // flags the exact row rects untranscribed) - the
                // 64x64 photo centres inside its frame, text clears it.
                const int x = e < 4 ? 25 : 329;
                const int y = 35 + 96 * static_cast<int>(e % 4);
                const Rgba tint = static_cast<int>(idx) == hof_highlight_
                                      ? Rgba{220, 60, 50, 255}
                                      : kWhite;
                hof_portrait(r, x, y);
                ui_font->draw(mfb, ps.X(x + 76), ps.Y(y + 4),
                              std::to_string(idx + 1) + ". " + r.first +
                                  (r.nick.empty() ? ""
                                                  : " \"" + r.nick + "\""),
                              tint, ts);
                if (!r.last.empty())
                    ui_font->draw(mfb, ps.X(x + 76), ps.Y(y + 22), r.last,
                                  tint, ts);
                ui_font->draw(mfb, ps.X(x + 76), ps.Y(y + 42),
                              "Score: " + std::to_string(r.score), tint, ts);
            }
        }
        if (ms.hof_clear)
            ui_font->draw_centred(mfb, ps.X(320), ps.Y(417), "Are you sure?",
                                  kGold, ts);
    }

    // Widgets: original faces by size (192x24 -> fr 0/15; 128x24 -> 9/12;
    // 64x16 -> 1/11); pressed/hover = +2,+2 shift; disabled = fr_d face.
    // List rows render as plain text over the page art (original list
    // style). Hover = this frame's hover pass over the widget list.
    const std::vector<Widget>& live = widgets_.widgets();
    for (const MenuWidget& w : items_) {
        const WidgetRect& b = w.rect;
        const bool hover = w.widget >= 0 &&
                           static_cast<std::size_t>(w.widget) < live.size() &&
                           live[static_cast<std::size_t>(w.widget)].hover;
        const bool selected =
            w.selected || (w.id >= kIdListBase && w.id - kIdListBase == ms.sel);
        if (w.text_row) {
            if (selected)
                fill_rect_alpha(mfb, b.x, b.y, b.w, b.h, Rgba{90, 70, 20, 255},
                                160);
            // Invalid save rows render dim and take no highlight.
            const Rgba tint = !w.enabled ? Rgba{88, 88, 94, 255}
                              : selected ? kGold
                              : hover    ? kWhite
                                         : kGrey;
            if (ui_font)
                ui_font->draw_centred(
                    mfb, b.x + b.w / 2,
                    b.y + (b.h - ui_font->line_height(ts)) / 2, w.label, tint,
                    ts);
            else
                draw_text_centred(mfb, b.x + b.w / 2, b.y + 3, 1, tint,
                                  w.label);
            continue;
        }
        if (w.edit) {
            // Name edit boxes: sunken white field, black text, caret when
            // focused (original: Win32 EDIT controls at (240,y)).
            fill_rect(mfb, b.x, b.y, b.w, b.h, Rgba{236, 236, 230, 255});
            outline_rect(mfb, b.x, b.y, b.w, b.h, 1,
                         selected ? kGold : Rgba{10, 10, 10, 255});
            if (ui_font && w.edit_text) {
                const std::string& t = *w.edit_text;
                const int tx = b.x + 4;
                const int ty2 = b.y + (b.h - ui_font->line_height(ts)) / 2;
                ui_font->draw(mfb, tx, ty2, t, Rgba{10, 10, 10, 255}, ts);
                // A real insertion caret (was an appended "_" that
                // only ever marked the tail). Vertical bar at the caret
                // index, Win32-style ~530 ms blink phase.
                if (selected && std::fmod(ms.caret_t, 1.06) < 0.53) {
                    const int cp = std::clamp(ms.caret_pos, 0,
                                              static_cast<int>(t.size()));
                    const int cx =
                        tx + ui_font->text_width(t.substr(0, cp), ts);
                    fill_rect(mfb, cx, b.y + 2,
                              std::max(1, static_cast<int>(ts)), b.h - 4,
                              Rgba{10, 10, 10, 255});
                }
            }
            continue;
        }
        if (w.swatch) {
            // Gang-colour swatch (0x63B5D0): the SELECTED colour's face is
            // fully grey 13158600 = 0xC8C8C8 (E12 — the recode had
            // inset the tint inside a grey ring); the others show their
            // COLORREF.
            fill_rect(mfb, b.x, b.y, b.w, b.h,
                      selected ? Rgba{200, 200, 200, 255} : w.tint);
            outline_rect(mfb, b.x, b.y, b.w, b.h, 1,
                         hover ? kGold : Rgba{10, 10, 10, 255});
            continue;
        }
        if (w.scroll_part != 0) {
            // The listbox scrollbar in the SB_CTL slider's skin —
            // the track = the slider groove, the arrow boxes + the thumb =
            // the slider knob (gold while hovered / dragged), black rules.
            const Rgba knob{220, 205, 160, 255};
            const Rgba rule{10, 10, 10, 255};
            if (w.scroll_part == 2) {
                fill_rect(mfb, b.x, b.y, b.w, b.h, Rgba{58, 48, 32, 255});
                outline_rect(mfb, b.x, b.y, b.w, b.h, 1, rule);
                const WidgetRect th = scroll_thumb(w);
                fill_rect(mfb, th.x, th.y, th.w, th.h,
                          (hover || ms.drag_id == w.id) ? kGold : knob);
                outline_rect(mfb, th.x, th.y, th.w, th.h, 1, rule);
            } else {
                fill_rect(mfb, b.x, b.y, b.w, b.h, hover ? kGold : knob);
                outline_rect(mfb, b.x, b.y, b.w, b.h, 1, rule);
                // The arrow glyph: a filled triangle, apex toward its
                // direction, centred in the box.
                const int tri_h = std::max(2, b.h / 3);
                const int cx = b.x + b.w / 2;
                const int top = b.y + (b.h - tri_h) / 2;
                for (int i = 0; i < tri_h; ++i) {
                    const int half = w.scroll_part < 0 ? i : tri_h - 1 - i;
                    fill_rect(mfb, cx - half, top + i, 2 * half + 1, 1, rule);
                }
            }
            continue;
        }
        if (w.slider) {
            // Slider (Q8 SB_CTL port): sunken groove, filled span, thumb;
            // the live value in a read-only box right of the track (the
            // original's (525,y)/(420,y) value edits).
            const Rgba groove =
                w.enabled ? Rgba{58, 48, 32, 255} : Rgba{60, 58, 54, 255};
            const Rgba fillc =
                w.enabled ? Rgba{170, 132, 40, 255} : Rgba{110, 106, 98, 255};
            const int gy = b.y + b.h / 3;
            const int gh = std::max(2, b.h / 3);
            fill_rect(mfb, b.x, gy, b.w, gh, groove);
            outline_rect(mfb, b.x, gy, b.w, gh, 1, Rgba{10, 10, 10, 255});
            const float t01 = static_cast<float>(w.s_pos - w.s_min) /
                              static_cast<float>(w.s_max - w.s_min);
            const int fillw = static_cast<int>(t01 * (b.w - 2));
            if (fillw > 0) fill_rect(mfb, b.x + 1, gy + 1, fillw, gh - 2, fillc);
            // Thumb: full-height knob at the position.
            const int tx = b.x + 1 + fillw - ps.W(3);
            fill_rect(mfb, std::max(b.x, tx), b.y, ps.W(6), b.h,
                      w.enabled ? (hover || ms.drag_id == w.id
                                       ? kGold
                                       : Rgba{220, 205, 160, 255})
                                : Rgba{130, 126, 118, 255});
            outline_rect(mfb, std::max(b.x, tx), b.y, ps.W(6), b.h, 1,
                         Rgba{10, 10, 10, 255});
            // Value box (64x16) right of the track.
            const int bx = b.x + b.w + ps.W(7);
            fill_rect(mfb, bx, b.y, ps.W(64), b.h, Rgba{236, 236, 230, 255});
            outline_rect(mfb, bx, b.y, ps.W(64), b.h, 1, Rgba{10, 10, 10, 255});
            if (ui_font)
                ui_font->draw(mfb, bx + ps.W(4),
                              b.y + (b.h - ui_font->line_height(ts)) / 2,
                              w.label,
                              w.enabled ? Rgba{10, 10, 10, 255}
                                        : Rgba{110, 110, 110, 255},
                              ts);
            continue;
        }
        if (w.art_frame >= 0) {
            // Art hotspot (0x645FF0): the sprite frame IS the clickable.
            // (wave-15): held-press draws the ODS_SELECTED inset (the
            // P3- owner-draw model, 0x642E40) — the face spinner /
            // gender arrows now depress like every labelled button instead
            // of reading as a no-op on similar heads.
            const bool art_pressed = hover && ms.lmb_down && w.enabled;
            const int aoff = art_pressed ? static_cast<int>(2 * ps.s) : 0;
            const auto& art_bank =
                w.art_bank == 1 ? as.menu_flags : menu_buttons;
            if (art_bank &&
                static_cast<std::size_t>(w.art_frame) < art_bank->size()) {
                const assets::Sprite& af =
                    (*art_bank)[static_cast<std::size_t>(w.art_frame)];
                if (af.w > 0)
                    draw_sprite_scaled(mfb, af, b.x + aoff, b.y + aoff, b.w,
                                       b.h);
            }
            if (art_pressed)
                fill_rect_alpha(mfb, b.x + aoff, b.y + aoff, b.w, b.h,
                                Rgba{30, 24, 12, 255}, 90);
            // rider: an INERT art toggle (the MMX dropped-arch row)
            // washes grey so the dead control is readable.
            if (!w.enabled)
                fill_rect_alpha(mfb, b.x, b.y, b.w, b.h,
                                Rgba{120, 120, 120, 255}, 140);
            if (hover) outline_rect(mfb, b.x, b.y, b.w, b.h, 1, kGold);
            continue;
        }
        const assets::Sprite* face = nullptr;
        if (menu_buttons) {
            const std::size_t frame =
                static_cast<std::size_t>(w.enabled ? w.face_n : w.face_d);
            if (menu_buttons->size() > frame) face = &(*menu_buttons)[frame];
        }
        // P3- held-LMB over the button = the retail pressed state
        // (owner-draw painter 0x642E40, ODS_SELECTED branch: the face floods
        // with the record's SHADOW colour and the art/text draw inset — art
        // +2,+2, text centre vs centre−1). The recode mirrors it: the hover
        // inset shift plus a shadow flood over the face; the label keeps the
        // idle ink like retail (feedback carries in the face, not the ink).
        const bool pressed = hover && ms.lmb_down;
        const int off = (hover || w.selected) ? static_cast<int>(2 * ps.s) : 0;
        if (face && ui_font) {
            draw_sprite_scaled(mfb, *face, b.x + off, b.y + off, b.w, b.h);
            if (pressed)
                fill_rect_alpha(mfb, b.x + off, b.y + off, b.w, b.h,
                                Rgba{62, 48, 30, 255}, 96);
            if (selected) outline_rect(mfb, b.x, b.y, b.w, b.h, 2, kGold);
            // Button text is BLACK in the original owner-draw painter (p5
            // §4.1 standard palette) — an explicit tint, NOT the bank's
            // native colours (the 800-set twin's native pixels are light and
            // washed out on the button faces).
            // UX9-03: the Briefing (Overview-deck) tray sits over the slide
            // ART — pale-gold hover ink vanished on light newsprint slides
            // (slide-2 "Next" nearly invisible), so the deck keeps the hover
            // shift but takes a DARK ink that reads on both the parchment
            // face and white paper. Every other page keeps the established
            // gold hover.
            const Rgba hover_ink =
                ms.page == MenuPage::Briefing ? Rgba{124, 32, 20, 255} : kGold;
            const Rgba tint = !w.enabled ? Rgba{110, 110, 110, 255}
                              : pressed  ? Rgba{10, 10, 10, 255}
                              : hover    ? hover_ink
                                         : Rgba{10, 10, 10, 255};
            // Labels track the page scale; shrink-to-fit keeps long words
            // inside the face art — per face, except the Opponents row's
            // shared scale.
            const float bs = label_scale(w);
            ui_font->draw_centred(
                mfb, b.x + b.w / 2 + off,
                b.y + (b.h - ui_font->line_height(bs)) / 2 + off, w.label, tint,
                bs);
        } else {
            draw_plain_button(mfb, w, hover);
        }
    }
    // The recode's Main-page "IN GAME: ..." key-hint footer is
    // gone with the modern keymap it advertised (retail's Main page has no
    // footer text, 0x635480).
    // Transient failure status on a framed plate (the
    // quit-confirm furniture, thinner) - Continue/Load failures were
    // previously invisible on screen.
    if (ui_font && ms.status_t > 0.0 && !ms.status.empty()) {
        std::string t = ms.status;
        if (t.size() > 52) t = t.substr(0, 49) + "...";
        fill_rect_alpha(mfb, ps.X(120), ps.Y(406), ps.W(400), ps.W(26),
                        Rgba{28, 18, 8, 255}, 210);
        outline_rect(mfb, ps.X(120), ps.Y(406), ps.W(400), ps.W(26),
                     std::max(1, ps.W(2)), Rgba{190, 60, 50, 255});
        ui_font->draw_centred(mfb, ps.X(320), ps.Y(412), t,
                              Rgba{235, 120, 100, 255}, ts);
    }
}

}  // namespace goc::game::ui
