// The business info popup (factory case 10),
// moved out of app.cpp's run() as a Screen for the window stack:
// its layout, draw, hover captions, cursor slots, click routing (the strip,
// the triplet, the wage page and the wave-16 confirm page) and the commands
// it issues — every world write goes through SimCommands.
//
// One floating window skinned with the original chrome, laid out to the
// original geometry (§8.3/§8.7): title = entity name; icon strip style 7
// (WindowIcons fr 6, four 24px action slots 'd'/'e'/'f'/'g' = widgets
// 100-103) across the client top; photo 64x64 at the content origin below
// it; the 26x25 BuildingWindow button triplet (408 sack / 409 raid / 410
// rate) at client (70,49)/(96,49)/(122,49); text rows under the photo; one
// dedicated status-line slot at the panel foot. The client height follows
// the content like the original's measure-and-resize commit (0x6B57C0) —
// no two strings ever share a row. The popup's target is the frame's
// street selection (FrameContext::sel).
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "game/app_context.h"
#include "game/cell_info.h"
#include "game/ui/screen.h"
#include "game/ui/ui_cues.h"

namespace goc::core {
struct Cell;
}
namespace goc::assets {
struct Sprite;
}
namespace goc::platform {
struct InputFrame;
}
namespace goc::game {
class WorldQueries;
}

namespace goc::game::ui {

inline constexpr int kBizW = 224, kBizH = 148;   // client w / min client h
inline constexpr int kBizStripH = 24;     // icon-strip band (§4 style 7)
inline constexpr int kBizBtnY = 49;       // triplet y below the strip
inline constexpr int kBizClusterH = 44;   // mode-4 rate cluster height
inline constexpr int kBizConfirmH = 60;   // modes 2/3/5 confirm cluster

struct BizPopup {
    float x = -1.0f, y = -1.0f;   // outer top-left; -1 = unplaced
    bool dragging = false;
    float drag_dx = 0.0f, drag_dy = 0.0f;
    // Modes 2/3/5 = the retail CONFIRM pages (0x6B0CF0: 102 'f' ->
    // mode 2 "Do you really want to shut down this business?", 103 'g' ->
    // mode 3 "...sell for $N?", 408 -> mode 5 sack; 411/412 = Yes/No).
    // While a confirm is up the other widgets wait. Mode 4 = the
    // SET-MANAGER-WAGE page (1: retail widget 410 opens a
    // $1..999 spinner whose commit writes the OCCUPIER person's wage,
    // person+0x7E, via Order_SetManagerWage 0x686220 -> Person_SetWagePaid
    // 0x4633B0 - NOT a protection tier; the old rate_level page mis-modelled
    // it. Block protection tiers stay on the management-book side).
    int mode = 1;          // 1 normal / 2 shut / 3 sell / 5 sack / 4 wage
    int wage = 24;         // staged wage $ (BizPanel+0x1C8, clamp 1..999)
    double spin_hold = 0.0;   // held-arrow repeat clock (300 ms gate)
    int spin_dir = 0;         // -1/+1 while an arrow is held
    std::string status;    // action feedback line (dedicated foot slot)
    std::string confirm_text;   // modes 2/3/5 question (built at click)
};

// Panel layout (client-box page px; y 0 = under the title bar). Shared by
// the draw and every hit test so boxes always match the pixels.
struct BizLayout {
    bool strip = false;      // business action strip (style 7)
    bool photo = false;      // photo frame at the content origin
    int content_y = 0;       // below the strip when present
    int header_x = 4;        // owner/header column
    int body_y = 22;         // first body row
    int body_rows = 0;
    int cluster_y = 0;       // mode-4 rate cluster top (0 = none)
    int ch = kBizH;          // client height (auto-sized)
};

// A hover caption arm (3): the widget under the cursor and how
// long it has been there (the 400 ms tooltip_request 0x42B4C0 gate).
struct BizHover {
    int id = 0;
    double t = 0.0;
};

class BizPopupWindow final : public Screen {
public:
    // The cached composed portrait for a stable seed (the book's face
    // cache — the popup's occupier plate shows the same head, UX8-07).
    using PortraitFn = std::function<const assets::Sprite*(std::uint32_t)>;

    // `roster` / `roster_sel` = the book's roster rows + selection (the
    // order recipient and the sack-confirm name slot read them live).
    BizPopupWindow(const AppContext& app, const WorldQueries& wq,
                   UiCues& cues, PortraitFn portrait,
                   const std::vector<std::size_t>& roster,
                   const int& roster_sel);

    BizPopup state;
    BizHover hover;   // the strip/triplet caption arm

    // Body-row pitch = the panel font's line height (font 4 semantics).
    int row_h() const { return row_h_; }
    BizLayout layout_for(const Selection& s, const core::Cell* cell) const;
    // W19-5: pixel-mask hit for the 26x25 BuildingWindow triplet button i.
    bool btn_mask_hit(int i, float mx, float my, int cx0, int cyc,
                      int S) const;
    // The captioned widget under the cursor: strip slots -> 100..103,
    // triplet -> 408/409/410, 0 = none.
    int widget_at(const Selection& s, float mx, float my, int S) const;
    // The caption arm: same widget -> its clock runs, another -> restart.
    void arm_hover(int widget, double dt);

    // Issue a cell-target order at the selected MASTER cell.
    void issue(int kind, const Selection& s, const char* verb);
    // Commit the staged manager wage onto the occupier person — the retail
    // widget-410 commit (SimCommands::set_manager_wage).
    void commit_wage(const Selection& s);
    // Universal ownership: the cell's owner (gang / the City / the civilian
    // occupier) stamped onto a fresh CellInfo — the popup's first line
    // ("Owner: <name>", attitude toward the player).
    void attach_owner(CellInfo& info, int fc, int fr) const;

    // The title drag follows the held mouse (x quantised to 4 px — the
    // wnd_drag 0x735F80 semantics).
    void follow_drag(const platform::InputFrame& in);
    // Wage-spinner hold repeat (§8.5 widgets 199/200: first step on press,
    // then after 300 ms one step every frame while held over the arrow —
    // the +0x130/+0x134 gate pair).
    void spin_repeat(const platform::InputFrame& in, double dt,
                     const FrameContext& fc, bool book_open);

    void draw(FrameContext& fc) override;
    // The hover caption plate (drawn above the popup: its own stack slot).
    void draw_caption(FrameContext& fc) const;
    int hit(const FrameContext& fc, float x, float y) const override;
    bool click(FrameContext& fc, float x, float y) override;

private:
    const AppContext& app_;
    const WorldQueries& wq_;
    UiCues& cues_;
    PortraitFn portrait_;
    const std::vector<std::size_t>& roster_;
    const int& roster_sel_;
    int row_h_ = 16;
};

// The popup's hover captions as their own stack slot (they paint above the
// popup and route nothing).
class BizCaptionWindow final : public Screen {
public:
    explicit BizCaptionWindow(const BizPopupWindow& popup) : popup_(popup) {}
    void draw(FrameContext& fc) override { popup_.draw_caption(fc); }

private:
    const BizPopupWindow& popup_;
};

}  // namespace goc::game::ui
