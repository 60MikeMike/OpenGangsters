// A full-screen map view's icon strip (WindowIcons.spr, the
// chrome draw 0x736FA0 L255-315: the style's strip frame (style-1) at the
// client origin, fr 8 (32x24) filler tiled to the client width).
// Retail has one strip per map-view window type:
//
//   style 1 — window type 2, the STREET VIEW (ctor 0x706E30 L69 this[16]=1):
//             fr 0 (288x24, twelve 24-px slots, ids 100..111). This is the
//             recode's iso street view.
//   style 2 — window type 1, the ROOFTOP VIEW (ctor 0x7534F0): fr 1 (480x24,
//             twenty slots, ids 100..119). Built on the
//             street by mistake; kept for the Rooftop view.
//   style 3 — window type 0, the CITY PLAN (ctor 0x4EAD90 this[16]=3): fr 2
//             (twenty slots, ids 100..119; 102). Press switch
//             0x4EC770 + 0x4EB620, captions 0x4EE380 (Tooltips row id-99),
//             help topics 0x4EBDA0, pressed faces 0x736FA0 case 3 (as
//             style 2 with 102 - its own slot - faceless instead of 103).
//
// Style 1 (Street view) evidence, re-read
//  - the ACTION switch is the view's update 0x709380 (vtable+0x0C) on the
//    press edge while the slot is hovered (L657-735): 100 'd' pause, 101 'e'
//    toggle dword_7C0BD8 ('?' help), 105 'i' centre on HQ, 106 'j' tagged
//    list, 107 'k' clear tagged windows, 108 'l' toggle +0x148 (the Flip
//    Screen / rotate arm), 109 'm' toggle map+0x984 (Remove Buildings);
//    102/103 go through 0x707B80 (City Plan / Rooftop View); 104, 110 and
//    111 have no case;
//  - the hover CAPTION is pushed by the hit-test 0x70BC00 L34:
//    tooltip_request(id - 61) for ids 100..109 — the authored Tooltips row
//    id-61 (1-based): Pause, Help, City Plan, Rooftop View, "" (104),
//    Center on Headquarters, Tagged Characters, Clear Tagged Windows, Flip
//    Screen, Remove Buildings;
//  - the PRESSED face (0x736FA0 L331-338, style 1): while LMB is held on the
//    slot, value = id-90 for 100..109, 104 none; frame value-1 (fr 9..18);
//  - the LATCHED faces (0x7074E0 L43-47 + L130 through the hover-face
//    helper 0x737990, style-1 arm = the same id-91 frame, 104 none): 108
//    while +0x148 (rotate armed), 101 while dword_7C0BD8 (help armed), 109
//    while map+0x984 == 0 (buildings removed), 100 while game+0x1FC
//    (paused, 0x46B570);
//  - the help-topic map is 0x709220 (vtable+0x78): 100->1 .. 109->48,
//    client (9) -> 502.
//
// All three views are the same kind of window, full screen with a
// frame (session init 0x72BA90: type 2 at (0,0), screen-8 x screen-25; +0x28 1,
// +0x2C 0 not movable, +0x30 0 not resizable, +0x44 2 one close box, +0x48 -1
// themed; the Rooftop ctor 0x7534F0 and the City Plan ctor 0x4EAD90 set the
// same). So the strip sits at (4,21) under a 21-px title bar, and the client
// starts at (4,45). Seen live: ui23_retail_x_button.png, ui19_rooftop_plain.png,
// ui19_cityplan_plain.png. The close box is hit 400 in all three updates
// (0x709380, 0x754E30, 0x4EC770 -> 0x738EB0, the quit dialog); Ctrl+Q does the
// same. Only the street sets a title (0x7074E0 L49-53, below).
#pragma once
#include <cstddef>
#include <functional>
#include <string>
#include <utility>
#include "game/app_assets.h"
#include "game/ui/screen.h"

namespace goc::game::ui {

// The strip style (window +0x40).
enum class StripStyle : unsigned char {
    Street = 1,    // window type 2 (0x706E30), fr 0, 12 slots
    Rooftop = 2,   // window type 1 (0x7534F0), fr 1, 20 slots
    CityPlan = 3,  // window type 0 (0x4EAD90), fr 2, 20 slots
};

// What a slot does in the recode (the retail action per id is in the
// tables in world_strip.cpp).
enum class StripAction : unsigned char {
    None,        // dead slot / filler / documented no-op
    Pause,       // 100: Game_TogglePause 0x46AF90 (SP: game+0x14E4 toggle)
    Help,        // 101 (street): toggle dword_7C0BD8, the '?' help mode
    CentreHq,    // 105: centre on the local gang's HQ (gang +0x2D0/+0x2D2)
    Flip,        // 108 (street): toggle +0x148, the Flip Screen arm
    RemoveBuildings,   // 109 (street): toggle map+0x984
    Layer,       // 108-117 (rooftop): RooftopView_ToggleOverlayLayer
                 // 0x754960
    Rooftop,     // 103 (street): 0x707B80 -> the type-1 Rooftop view
    Footprint,   // 104 (rooftop / city plan): arm the street footprint
                 // (0x753DD0 L27-49 / 0x4EB620 L27-45)
    CityPlan,    // 102 (street / rooftop): 0x707B80 / 0x753DD0 -> the
                 // type-0 City Plan
    FootprintRooftop,   // 103 (city plan): 0x4EB620 L8-25, arm the
                        // rooftop footprint
    TaggedList,  // 106 (every view): raise / open the type-8 list
    ClearWatch,  // 107 (every view): 0x753150, close the type-6 windows
};

struct WorldStripState {
    bool visible = false;   // the view is up (set per frame)
    float mx = -1.0f, my = -1.0f;   // the pointer (screen px)
    bool lmb = false;       // the left button is held
    int hover = 0;          // the captioned slot (0 = none)
    double hover_t = 0.0;   // how long it has been hovered (s)
    bool dismissed = false; // a press dismissed the caption (0x739130)
    std::string help_popup; // the open '?' topic window text ("" = none)
    // The street's title (0x7074E0 L49-53: each frame, the line for
    // the cell under the pointer, 0x7381B0 -> 0x70A8A0, in ink 255; a cell
    // with no line leaves the last one up).
    std::string title;
};

class WorldStripWindow final : public Screen {
public:
    static constexpr int kSlot = 24;      // slot pitch (design px)
    static constexpr int kH = 24;         // strip height (fr 0/1, fr 8)
    // The window's frame (the borders are 4,
    // the title 21). The client starts below the title bar and the strip.
    static constexpr int kBorder = 4;
    static constexpr int kTitleH = 21;
    static constexpr int kFrameW = 8;     // cw = screen w - 8
    static constexpr int kFrameH = 25;    // ch = screen h - 25, strip included
    static constexpr int kBandH = kTitleH + kH;
    static constexpr int kFillFrame = 8;  // 32x24 filler tile
    static constexpr int kFirstId = 100;
    // The '?' topic window (0x7368C0 L77-102, 0x62CC00 at (100,100)
    // 300x200, design px).
    static constexpr int kHelpX = 100, kHelpY = 100;
    static constexpr int kHelpW = 300, kHelpH = 200;
    static constexpr int kClientWidget = 9;   // the view's client widget

    struct Actions {
        std::function<void()> pause;
        std::function<void()> centre_hq;
        // Rooftop: 0x754960(mask) — the app applies toggle_layers
        // to the view's layer word (0x800 = the territory overlay).
        std::function<void(unsigned)> layer;
        // Street: 108 toggles the rotate arm, 109 map+0x984.
        std::function<void()> flip;
        std::function<void()> remove_buildings;
        // The latched-face states the app owns: 100 paused, 108 rotate
        // armed, 109 buildings removed (101 = help_mode below); on the
        // Rooftop 104 (footprint armed) and the set filter bits 108-116.
        std::function<bool(int)> latched;
        // Street 103 opens the Rooftop; rooftop 104 toggles the
        // street-footprint tool.
        std::function<void()> rooftop;
        std::function<void()> footprint;
        // 102 opens the City Plan (street / rooftop); on the plan
        // 103 toggles the rooftop footprint.
        std::function<void()> city_plan;
        std::function<void()> footprint_rooftop;
        // 106 the tagged list, 107 clear the watch windows.
        std::function<void()> tagged_list;
        std::function<void()> clear_watch;
        // The message strip (draw 0x482800) at the
        // band's top-right berth (client right - 132): the face of slot
        // 0..4 (MsgReader::strip_face, -1 none) and the press of 408-412
        // (408-411 open the reader on that category 0x482770, 412 toggles
        // Override 0x482930). Unset = no strip.
        std::function<int(int)> msg_face;
        std::function<void(int)> msg_press;
        // The close box 400 (0x738EB0, the quit dialog).
        std::function<void()> close_box;
    };
    // The message strip berth: x from client right - 132 (0x7073D0: +456 =
    // w - 132), so fb_w - 136 (design px), five 24-px slots 408..412
    // (WindowIcons fr5 = the 96-px category base).
    static constexpr int kMsgStripRight = 136;
    static constexpr int kMsgFirstId = 408;

    // `help_mode` is the app's '?' latch — retail's ONE global
    // dword_7C0BD8, shared with the book's help pad (nullptr = no help).
    WorldStripWindow(const AppAssets& assets, StripStyle style, Actions acts,
                     bool* help_mode = nullptr)
        : assets_(assets), style_(style), acts_(std::move(acts)),
          help_mode_(help_mode) {}

    WorldStripState state;
    StripStyle style() const { return style_; }
    // The strip follows the full-screen view (street style 1 <->
    // rooftop style 2; 0x707B80 / 0x753FD0 restyle the new window).
    void set_style(StripStyle s) { style_ = s; }

    // ---- the retail tables (pure; test-pinned) ----
    // The WindowIcons strip frame of a style (style - 1).
    static int strip_frame(StripStyle s) { return static_cast<int>(s) - 1; }
    // The last id the strip art carries (street 111, rooftop 119).
    static int last_art_id(StripStyle s);
    // The widget id under (x,y) for strip scale S (0 = off the strip). Any
    // point on the strip row answers (ids past the art are filler).
    static int slot_at(int S, int fb_w, float x, float y);
    // The retail hit code under (x,y) (0x70BC00 = 0x735820 + the
    // message buttons): 1-8 the frame's edges, 9 client, 11 past the strip's
    // art, 100+ the slots, 400 close box, 402 title, 408-412 the messages.
    static int hit_code(StripStyle s, int S, int fb_w, int fb_h, float x,
                        float y);
    // The cursor of a code (0x735F80 with +0x2C and +0x30 clear; -1 = the
    // client, which leaves the caller's crosshair or armed cursor).
    static int cursor_for(int code);
    // The recode action of a slot id.
    static StripAction action_for(StripStyle s, int id);
    // The pressed / latched face WindowIcons frame, -1 = none.
    static int pressed_frame(StripStyle s, int id);
    // Rooftop: the 0x754960 argument the press switch passes for
    // a layer slot (108..117; -1 = not a layer slot). 117 Clear passes 0.
    static int layer_mask(int id);
    // 0x754960 + the 0x407531 flag op on the view word (+0x200): a set
    // bit clears (op 0x800000), a clear bit sets (op 1); mask 0 clears
    // 0xFF8 (every layer bit 8..0x800).
    static unsigned toggle_layers(unsigned word, unsigned mask);
    // The view's vtable+0x78 Help.dat topic of a widget (1-based record
    // id, 0 = none): street 0x709220, rooftop 0x754800.
    static int help_topic(StripStyle s, int id);
    // The 1-based Tooltips row of a strip slot (0 = none): street
    // 0x70BC00 id-61, rooftop 0x756DB0 id-80.
    static int tooltip_row(StripStyle s, int id);

    // Per-frame pointer feed (hover arm + the held-press face).
    void track(float mx, float my, bool lmb, int S, int fb_w, double dt);

    void draw(FrameContext& fc) override;
    int hit(const FrameContext& fc, float x, float y) const override;
    bool click(FrameContext& fc, float x, float y) override;

private:
    bool help_armed() const { return help_mode_ && *help_mode_; }
    void open_help(int topic);
    void draw_face(present::Framebuffer& out, int S, int id) const;
    void draw_help(present::Framebuffer& out, int S) const;

    const AppAssets& assets_;
    StripStyle style_;
    Actions acts_;
    bool* help_mode_;
};

}  // namespace goc::game::ui
