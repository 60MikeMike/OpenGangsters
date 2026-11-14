// The map views' icon strips (see world_strip.h for the
// retail anchors).
//
// ---- Style 1: the STREET VIEW strip (window type 2) -------------
// Retail action per slot (the update 0x709380's press switch L657-735) and
// its authored caption (Tooltips row id-61, 0x70BC00 L34):
//
//   id  caption                  retail                          recode
//   100 Pause                    'd' Game_TogglePause 0x46AF90   LIVE
//   101 Help                     'e' toggle dword_7C0BD8 ('?')   LIVE (s1)
//   102 City Plan                0x707B80: replace the view by   LIVE (s2)
//                                a type-0 City Plan
//   103 Rooftop View             0x707B80: replace the view by   LIVE (s3)
//                                a type-1 Rooftop View
//   104 (no caption)             no case, no face, help topic 0  dead
//   105 Center on Headquarters   'i' vtable+0x74(96·hqX+48,      LIVE
//                                96·hqY+48, 1)
//   106 Tagged Characters        'j' raise / open the type-8     LIVE (s4)
//                                window (400,70) 96x96
//   107 Clear Tagged Windows     'k' 0x753150: close the type-6  LIVE (s4)
//                                and type-7 windows
//   108 Flip Screen              'l' toggle +0x148 (the rotate   LIVE
//                                arm)
//   109 Remove Buildings         'm' toggle map+0x984 (0 = every LIVE (s5)
//                                core cell cut to the ground,
//                                0x5C7430 L189/L396)
//   110, 111 (no caption)        no case, no face                dead
//
//  (s1) 101 sets the app's '?' latch (retail's ONE global dword_7C0BD8 —
//       the book's help pad shares it). While armed (0x7368C0 L32-36) the
//       hover captions and button actions stop; the next press on the
//       street (a strip slot, or the city client = widget 9) disarms and
//       opens that widget's 0x709220 topic in the (100,100) 300x200 topic
//       window (0x7368C0 L77-102). Reductions: the windows routed ahead of
//       the strip (reader, watch windows, popups, clock) keep their own
//       press while armed (their vtable+0x78 topics are not ported); the
//       topic window is a plate dismissed by the next press (the recode's
//       book help popup convention), not a draggable type-11 window; the
//       '?' key (byte_8FCC45) is not bound.
//  (s2) the City Plan (game/ui/city_plan_window.h); the strip
//       restyles to style 3 while it is up.
//  (s3) the Rooftop View (game/ui/rooftop_window.h); the strip
//       restyles to style 2 while it is up.
//  (s4) the type-8 list and the type-6 watch windows live in
//       game/ui/watch_windows.h (no type-7 class exists). The 106
//       grey face (0x737CD0 fr 78, drawn by 0x7074E0 L124 while gang
//       +0x108 roster A, the +0x488 accountant and the +0x48C lawyer are
//       all empty) is not drawn: the recode does not model roster A.
//  (s5) through IsoView::set_buildings_removed; like retail it acts only
//       while the cut-away master option is on (0x5C7430 L285 map+0x2534,
//       the recode's V / B cut-away).
//
// ---- Style 2: the ROOFTOP VIEW strip (window type 1; ) --
// Carried by the Rooftop view (game/ui/rooftop_window.h).
// Retail action per slot (the update 0x754E30's press switch, L404-539 +
// the style-2 pre-hook 0x753DD0 called at L412 / disasm 00755715) and its
// authored caption (Help\Tooltips row id-80, 0x756DB0 L16):
//
//   id  caption                  retail                          recode
//   100 Pause                    Game_TogglePause 0x46AF90       LIVE
//   101 Help                     toggle '?' mode dword_7C0BD8    LIVE (s1)
//   102 City Plan                open the type-0 whole-city view LIVE (s2)
//                                (0x753DD0 L44-68)
//   103 Rooftop View             dead in style 2 (no handler, no dead
//                                pressed face, help topic 0)
//   104 Street View              the street-footprint tool       LIVE (r1)
//                                (0x753DD0 L19-41 + 0x753FD0)
//   105 Center on Headquarters   centre on gang+0x2D0/+0x2D2     LIVE
//                                (vtable+0x74 0x754180)
//   106 Tagged Characters        raise / open the type-8 window  LIVE (s4)
//   107 Clear Tagged Windows     close the type-6/7 windows      LIVE (s4)
//   108-117 Territory, Lieutenant's Area, Controlled Businesses, Land
//       Value, Security, Hostility, Business Types, Crime Hot Spots,
//       Recent Events, Clear     RooftopView_ToggleOverlayLayer
//                                0x754960(0x800,8,0x20,0x10,0x80,0x200,
//                                0x100,0x400,0x40,0)
//       Every filter slot toggles the Rooftop's word and shows its
//       latched face; the Rooftop draws 0x800 Territory and 0x10 Land
//       Value (+ the 0x690 scale legend); the others carry no tint (r2)
//  (r1) 0x753DD0 arms the footprint, a client press opens the
//       Street view on its centre (0x753FD0).
//  (r2) the legend windows / lot vmethods / event pass: -Q7.
//
// ---- Style 3: the CITY PLAN strip (window type 0; 102) -----------
// Retail action per slot (the update 0x4EC770's press switch + the
// footprint pre-hook 0x4EB620) and its caption (Tooltips row id-99,
// 0x4EE380 L14-17):
//
//   id  caption                  retail                          recode
//   100 Pause                    Game_TogglePause                LIVE
//   101 Help                     toggle dword_7C0BD8 ('?')       LIVE (s1)
//   102 City Plan                its own view: no case, no face  dead
//   103 Rooftop View             0x4EB620: the rooftop footprint LIVE
//                                (this[79]=1); a press opens a
//                                Rooftop on its centre (0x4EB730)
//   104 Street View              0x4EB620: the street footprint  LIVE
//   105 Center on Headquarters   vt+0x74 0x4EBB10(96hqX+48,..,1) LIVE
//   106/107                      the tagged-character actions    (s4)
//   108-117                      0x4EBF00(0x800,8,0x20,0x10,0x80, LIVE
//                                0x200,0x100,0x400,0x40,0) - the
//                                Rooftop's masks; the plan draws
//                                0x800 + 0x10 (city_plan_view.cpp)
#include "game/ui/world_strip.h"

#include <algorithm>
#include <sstream>
#include <string>
#include <vector>

#include "game/ui/chrome.h"
#include "game/ui/hud_style.h"
#include "game/ui/scaled_blit.h"

namespace goc::game::ui {

using assets::Rgba;

int WorldStripWindow::last_art_id(StripStyle s) {
    // fr 0 = 288 px (12 slots), fr 1 = 480 px (20 slots).
    return s == StripStyle::Street ? 111 : 119;
}

int WorldStripWindow::slot_at(int S, int fb_w, float x, float y) {
    if (S <= 0 || x < 0.0f || y < 0.0f || x >= static_cast<float>(fb_w))
        return 0;
    const int m_x = static_cast<int>(x), m_y = static_cast<int>(y);
    // The message strip's five slots 408-412. 0x70BC00 tests its
    // own row, client y -24..0, one pixel more than the strip's.
    const int mx0 = fb_w - kMsgStripRight * S;
    if (m_y >= kTitleH * S && m_y <= kBandH * S && m_x >= mx0 &&
        m_x < mx0 + 5 * kSlot * S)
        return kMsgFirstId + (m_x - mx0) / (kSlot * S);
    // 0x735820: the strip row is 21 < y <= 45, inside the side bands.
    if (m_y <= kTitleH * S || m_y > kBandH * S) return 0;
    if (m_x < kBorder * S || m_x > fb_w - kFrameW * S) return 0;
    return kFirstId + (m_x - kBorder * S) / (kSlot * S);
}

int WorldStripWindow::hit_code(StripStyle s, int S, int fb_w, int fb_h,
                               float x, float y) {
    if (S <= 0) return 0;
    const int id = slot_at(S, fb_w, x, y);
    if (id >= kMsgFirstId) return id;
    const int art = (last_art_id(s) - kFirstId + 1) * kSlot;
    return wnd_hit(S, 0, 0, fb_w / S - kFrameW, fb_h / S - kFrameH, kH, art, x,
                   y);
}

int WorldStripWindow::cursor_for(int code) {
    switch (code) {
        case 9: return -1;
        case 0:
        case 11:
        case 402: return 9;   // +0x2C clear: not movable
        default: break;
    }
    if (code >= 1 && code <= 8) return 9;   // +0x30 clear: not resizable
    return 8;
}

StripAction WorldStripWindow::action_for(StripStyle s, int id) {
    if (s == StripStyle::Street) {
        // 0x709380 L691-735 (the cases the recode can carry out).
        switch (id) {
            case 100: return StripAction::Pause;
            case 101: return StripAction::Help;
            case 105: return StripAction::CentreHq;
            case 102: return StripAction::CityPlan;
            case 103: return StripAction::Rooftop;
            case 106: return StripAction::TaggedList;
            case 107: return StripAction::ClearWatch;
            case 108: return StripAction::Flip;
            case 109: return StripAction::RemoveBuildings;
            default: return StripAction::None;
        }
    }
    if (s == StripStyle::CityPlan) {
        // 0x4EC770 L216-330 + 0x4EB620.
        switch (id) {
            case 100: return StripAction::Pause;
            case 101: return StripAction::Help;
            case 103: return StripAction::FootprintRooftop;
            case 104: return StripAction::Footprint;
            case 105: return StripAction::CentreHq;
            case 106: return StripAction::TaggedList;
            case 107: return StripAction::ClearWatch;
            default: break;
        }
        if (id >= 108 && id <= 117) return StripAction::Layer;
        return StripAction::None;
    }
    switch (id) {
        case 100: return StripAction::Pause;
        case 101: return StripAction::Help;   // 0x754E30 L531-535
        case 102: return StripAction::CityPlan;    // (0x753DD0)
        case 104: return StripAction::Footprint;   // (0x753DD0)
        case 105: return StripAction::CentreHq;
        case 106: return StripAction::TaggedList;
        case 107: return StripAction::ClearWatch;
        default: break;
    }
    // Every filter slot toggles the view word through 0x754960
    // (the Rooftop draws 0x800 + 0x10; the other bits are carried, see
    // present/views/rooftop_view.cpp).
    if (id >= 108 && id <= 117) return StripAction::Layer;
    return StripAction::None;
}

int WorldStripWindow::pressed_frame(StripStyle s, int id) {
    if (s == StripStyle::Street) {
        // 0x736FA0 L331-338 (style 1) / 0x737990 case 0: value = id-90 for
        // 100..109, 104 none; the drawn frame is value-1.
        if (id < 100 || id > 109 || id == 104) return -1;
        return id - 91;                  // fr 9..18
    }
    // 0x736FA0 L333-378 (style 2): value = id-90 for 100..107, 103 -> 0,
    // 108..117 -> 21..30; the drawn frame is value-1. Style 3 (L387-425)
    // is the same table with 102 -> 0 instead of 103.
    const int dead = s == StripStyle::CityPlan ? 102 : 103;
    if (id < 100 || id > 117 || id == dead) return -1;
    if (id >= 108) return id - 88;   // 21..30 -> fr 20..29
    return id - 91;                  // 10..17 -> fr 9..16
}

int WorldStripWindow::layer_mask(int id) {
    // 0x754E30's layer arm: RooftopView_ToggleOverlayLayer 0x754960 with
    // these arguments for 108..117.
    static constexpr int kMask[10] = {0x800, 8,     0x20,  0x10, 0x80,
                                      0x200, 0x100, 0x400, 0x40, 0};
    return (id >= 108 && id <= 117) ? kMask[id - 108] : -1;
}

unsigned WorldStripWindow::toggle_layers(unsigned word, unsigned mask) {
    // 0x754960 L28-56: mask 0 -> {0x800000, 4088} = clear 0xFF8; else the
    // bit's current state picks op 0x800000 (clear) or 1/49/65/129 (set;
    // 49/65/129 also open the 8/0x20/0x100 legend windows: game/ui/legend_windows).
    if (mask == 0) return word & ~0xFF8u;
    return (word & mask) ? (word & ~mask) : (word | mask);
}

int WorldStripWindow::help_topic(StripStyle s, int id) {
    if (s == StripStyle::Street) {
        // 0x709220 (vtable+0x78 of type 2).
        switch (id) {
            case kClientWidget: return 502;
            case 100: return 1;
            case 101: return 2;
            case 102: return 3;
            case 103: return 4;
            case 105: return 6;
            case 106: return 7;
            case 107: return 8;
            case 108: return 47;
            case 109: return 48;
            default: break;
        }
        if (id >= 408 && id <= 412) return id - 324;   // 84..88
        if (id >= 413 && id <= 418) return id - 363;   // 50..55
        return 0;                                      // 104 'h' -> 0
    }
    if (s == StripStyle::CityPlan) {
        // 0x4EBDA0 (vtable+0x78 of type 0): 102 'f' -> 0, 103 -> 4.
        if (id == kClientWidget) return 500;
        if (id == 100) return 1;
        if (id >= 101 && id <= 117) return id == 102 ? 0 : id - 99;
        if (id >= 408 && id <= 412) return id - 324;   // 84..88
        return 0;
    }
    // 0x754800 (vtable+0x78 of type 1, via 0x408427).
    if (id == kClientWidget) return 501;
    if (id == 100) return 1;
    if (id >= 101 && id <= 117) return id == 103 ? 0 : id - 99;
    if (id >= 408 && id <= 412) return id - 324;   // 84..88
    return 0;
}

int WorldStripWindow::tooltip_row(StripStyle s, int id) {
    if (s == StripStyle::Street)
        // 0x70BC00 L34: tooltip_request(id - 61) for 100..109 (104's row
        // 43 is authored empty).
        return (id >= 100 && id <= 109) ? id - 61 : 0;
    // 0x756DB0 L14-16: tooltip_request(id - 80) for 100..117; the City
    // Plan's 0x4EE380 L14-17: id - 99 (rows 1..18).
    if (s == StripStyle::CityPlan)
        return (id >= 100 && id <= 117) ? id - 99 : 0;
    return (id >= 100 && id <= 117) ? id - 80 : 0;
}

void WorldStripWindow::track(float mx, float my, bool lmb, int S, int fb_w,
                             double dt) {
    state.mx = mx;
    state.my = my;
    state.lmb = lmb;
    // '?' armed: every hover id is forced to 0 (0x7368C0 L32-36).
    const int id =
        (state.visible && !help_armed()) ? slot_at(S, fb_w, mx, my) : 0;
    const int cap = tooltip_row(style_, id) ? id : 0;
    if (cap == state.hover) {
        if (cap != 0) state.hover_t += dt;
    } else {
        state.hover = cap;
        state.hover_t = 0.0;
        state.dismissed = false;
    }
}

void WorldStripWindow::draw_face(present::Framebuffer& out, int S,
                                 int id) const {
    const int fr = pressed_frame(style_, id);
    const auto& bank = assets_.winicons_bank;
    if (fr < 0 || !bank || static_cast<std::size_t>(fr) >= bank->size())
        return;
    const assets::Sprite& ov = (*bank)[static_cast<std::size_t>(fr)];
    if (ov.w > 0)
        draw_sprite_scaled(out, ov, (kBorder + (id - kFirstId) * kSlot) * S,
                           kTitleH * S, ov.w * S, ov.h * S);
}

void WorldStripWindow::draw(FrameContext& fc) {
    if (!state.visible) return;
    const auto& bank = assets_.winicons_bank;
    if (!bank || bank->size() <= 29) return;
    present::Framebuffer& out = fc.fb;
    const int S = fc.wnd_scale;
    // The frame and title (0x736FA0 L117-254, then the strip).
    const int cw = out.w / S - kFrameW, ch = out.h / S - kFrameH;
    draw_chrome_frame(out, assets_, S, 0, 0, cw, ch);
    if (style_ == StripStyle::Street && assets_.pal)
        draw_chrome_title_centred(out, assets_, S, 0, 0, cw, state.title,
                                  (*assets_.pal)[255]);
    // The style's strip art at the strip origin, fr 8 filler to the width
    // (0x736FA0 L255-301).
    const int sx0 = kBorder * S, sy0 = kTitleH * S;
    const assets::Sprite& strip =
        (*bank)[static_cast<std::size_t>(strip_frame(style_))];
    if (strip.w > 0)
        draw_sprite_scaled(out, strip, sx0, sy0, strip.w * S, strip.h * S);
    const assets::Sprite& fill = (*bank)[kFillFrame];
    if (fill.w > 0)
        for (int fx = sx0 + strip.w * S; fx < sx0 + cw * S; fx += fill.w * S)
            draw_sprite_clipped(out, fill, fx, sy0, S, sx0 + cw * S);
    // The pressed face while the button is held on a slot (0x736FA0
    // L316-455; not while '?' is armed: the hover id is 0 then).
    if (state.lmb && !help_armed())
        draw_face(out, S, slot_at(S, out.w, state.mx, state.my));
    // The latched faces, after the chrome (0x7074E0 L43-47 + L130).
    if (style_ == StripStyle::Street) {
        if (acts_.latched && acts_.latched(108)) draw_face(out, S, 108);
        if (help_armed()) draw_face(out, S, 101);
        if (acts_.latched && acts_.latched(109)) draw_face(out, S, 109);
        if (acts_.latched && acts_.latched(100)) draw_face(out, S, 100);
    } else {
        // The set filter bits show their faces (the latched face in
        // the palette-exact ui19_rooftop_filter_*.png frames; the writer
        // path is the 0x754960 flag op, not traced), then 0x756FE0's
        // 101 (L244-245), 104 (footprint armed) and 100 (paused) faces.
        for (int id = 108; id <= 116; ++id)
            if (acts_.latched && acts_.latched(id)) draw_face(out, S, id);
        if (help_armed()) draw_face(out, S, 101);
        // The plan's tail (0x4EE5B0 L1090-1096): the armed footprint shows
        // 103 (rooftop) or 104 (street).
        if (style_ == StripStyle::CityPlan && acts_.latched &&
            acts_.latched(103))
            draw_face(out, S, 103);
        if (acts_.latched && acts_.latched(104)) draw_face(out, S, 104);
        if (acts_.latched && acts_.latched(100)) draw_face(out, S, 100);
    }
    // The message strip 0x482800 — fr5 (the four category
    // icons) at the berth, each slot's face over it (lit 49+i on the 1 s
    // blink inside a category's 5 s deadline, 57+i muted), then the 5th
    // slot's telegram fr53 / red cross fr61 (Override).
    if (acts_.msg_face && bank->size() > 61) {
        const int x0 = out.w - kMsgStripRight * S;
        const auto put = [&](int fr, int sx) {
            const assets::Sprite& sp = (*bank)[static_cast<std::size_t>(fr)];
            if (sp.w > 0)
                draw_sprite_scaled(out, sp, sx, sy0, sp.w * S, sp.h * S);
        };
        put(5, x0);
        for (int i = 0; i < 4; ++i) {
            const int fr = acts_.msg_face(i);
            if (fr >= 0) put(fr, x0 + i * kSlot * S);
        }
        const int f4 = acts_.msg_face(4);
        if (f4 >= 0) put(f4, x0 + 4 * kSlot * S);
    }
    if (!state.help_popup.empty()) draw_help(out, S);
    // The hover caption: the 400 ms tooltip_request 0x42B4C0 arm, then the
    // authored row rides until the pointer leaves the slot (a press
    // dismisses it, 0x739130). Anchor = the slot x, strip bottom + 15
    // (0x735820 L106: y+21+stripH+15; the slot's x starts past the border).
    const int row = tooltip_row(style_, state.hover);
    if (row <= 0 || state.hover_t < 0.4 || state.dismissed) return;
    const auto& tips = assets_.tooltips;
    const std::size_t ti = static_cast<std::size_t>(row - 1);
    if (ti >= tips.size() || tips[ti].empty() || !assets_.pal) return;
    const std::string& cap = tips[ti];
    const SprFont* cf = assets_.tip_font    ? &*assets_.tip_font
                        : assets_.ui_font   ? &*assets_.ui_font
                                            : nullptr;
    const int tw =
        cf ? cf->text_width(cap, 1) : static_cast<int>(cap.size()) * 6;
    const int th = cf ? cf->line_height(1) : 10;
    const int w = tw + 12, h = th + 8;
    int ax = (kBorder + (state.hover - kFirstId) * kSlot) * S;
    int ay = (kBandH + 15) * S;
    ax = std::clamp(ax, 0, std::max(0, out.w - w));
    ay = std::clamp(ay, 0, std::max(0, out.h - h));
    // The plan-view chip's plate style (palette 253/213/134, the business
    // popup captions' discipline).
    const auto& pal = *assets_.pal;
    fill_rect_alpha(out, ax, ay, w, h, pal[253], 245);
    outline_rect(out, ax, ay, w, h, 1, pal[213]);
    hud_text(out, cf, ax + 6, ay + 4, 2, pal[134], cap);
}

void WorldStripWindow::draw_help(present::Framebuffer& out, int S) const {
    // The '?' topic window: (100,100) 300x200 design px, the topic word-
    // wrapped to the client (the book popup's plate colours).
    const SprFont* f = assets_.ui_font ? &*assets_.ui_font : nullptr;
    const int x0 = kHelpX * S, y0 = kHelpY * S;
    const int w = kHelpW * S, h = kHelpH * S;
    fill_rect_alpha(out, x0, y0, w, h, Rgba{212, 196, 160, 255}, 248);
    outline_rect(out, x0, y0, w, h, std::max(1, 2 * S), Rgba{74, 58, 30, 255});
    const int pad = 10 * S;
    const int lh = hud_line_height(f, S);
    std::vector<std::string> lines;
    std::istringstream hs(state.help_popup);
    std::string ln;
    while (std::getline(hs, ln)) {
        std::istringstream ws(ln);
        std::string word, cur;
        while (ws >> word) {
            const std::string cand = cur.empty() ? word : cur + " " + word;
            if (!cur.empty() && hud_text_width(f, cand, S) > w - 2 * pad) {
                lines.push_back(cur);
                cur = word;
            } else {
                cur = cand;
            }
        }
        if (!cur.empty()) lines.push_back(cur);
    }
    int y = y0 + pad;
    for (std::size_t i = 0; i < lines.size() && y + lh <= y0 + h - pad / 2;
         ++i, y += lh)
        hud_text(out, f, x0 + pad, y, S,
                 i == 0 ? Rgba{120, 30, 20, 255} : Rgba{40, 28, 12, 255},
                 lines[i]);
}

void WorldStripWindow::open_help(int topic) {
    // 0x7368C0 L77-102: clear the latch, open the topic (0x589F90's miss
    // string for an unmapped / empty topic; record ids are 1-based).
    *help_mode_ = false;
    const auto& topics = assets_.help_topics;
    const std::size_t row = static_cast<std::size_t>(topic > 0 ? topic - 1 : 0);
    if (topic > 0 && row < topics.size() && !topics[row].empty())
        state.help_popup = topics[row];
    else
        state.help_popup = "Sorry, No help available on this topic.";
}

int WorldStripWindow::hit(const FrameContext& fc, float x, float y) const {
    if (!state.visible) return -1;
    return cursor_for(
        hit_code(style_, fc.wnd_scale, fc.fb.w, fc.fb.h, x, y));
}

bool WorldStripWindow::click(FrameContext& fc, float x, float y) {
    if (!state.visible) return false;
    const int id = slot_at(fc.wnd_scale, fc.fb.w, x, y);
    // An open topic window closes on the next press.
    if (!state.help_popup.empty()) {
        state.help_popup.clear();
        return true;
    }
    // '?' armed: this press asks for the widget's topic (a strip slot, else
    // the view client) — no action fires.
    if (help_armed()) {
        open_help(help_topic(style_, id ? id : kClientWidget));
        return true;
    }
    if (id == 0) {
        // The client is the city's, the rest of the frame is the
        // window's (no code but 400 acts: the title doesn't drag, the edges
        // don't resize).
        const int code = hit_code(style_, fc.wnd_scale, fc.fb.w, fc.fb.h, x, y);
        if (code == 9 || code == 0) return false;
        if (code == 400) {
            state.dismissed = true;   // 0x40745A
            if (acts_.close_box) acts_.close_box();
        }
        return true;
    }
    state.dismissed = true;   // 0x40745A -> 0x739130 on every case
    if (id >= kMsgFirstId && id < kMsgFirstId + 5) {
        if (acts_.msg_press) acts_.msg_press(id);
        return true;
    }
    switch (action_for(style_, id)) {
        case StripAction::Pause:
            if (acts_.pause) acts_.pause();
            break;
        case StripAction::Help:
            if (help_mode_) *help_mode_ = !*help_mode_;
            break;
        case StripAction::CentreHq:
            if (acts_.centre_hq) acts_.centre_hq();
            break;
        case StripAction::Flip:
            if (acts_.flip) acts_.flip();
            break;
        case StripAction::RemoveBuildings:
            if (acts_.remove_buildings) acts_.remove_buildings();
            break;
        case StripAction::Layer:
            if (acts_.layer)
                acts_.layer(static_cast<unsigned>(layer_mask(id)));
            break;
        case StripAction::Rooftop:
            if (acts_.rooftop) acts_.rooftop();
            break;
        case StripAction::Footprint:
            if (acts_.footprint) acts_.footprint();
            break;
        case StripAction::CityPlan:
            if (acts_.city_plan) acts_.city_plan();
            break;
        case StripAction::FootprintRooftop:
            if (acts_.footprint_rooftop) acts_.footprint_rooftop();
            break;
        case StripAction::TaggedList:
            if (acts_.tagged_list) acts_.tagged_list();
            break;
        case StripAction::ClearWatch:
            if (acts_.clear_watch) acts_.clear_watch();
            break;
        case StripAction::None:
            break;
    }
    // The press lands on the view's strip, never the city below.
    return true;
}

}  // namespace goc::game::ui
