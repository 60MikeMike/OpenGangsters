// The street window's frame and the quit dialog behind its close box
// (0x735820; 0x738EB0, 0x5A8D00, 0x5A8D40; the capture
//).
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "game/frame_context.h"
#include "game/modal_stack.h"
#include "game/ui/chrome.h"
#include "game/ui/quit_dialog.h"
#include "game/ui/world_strip.h"
#include "platform/sdl/sdl_platform.h"
#include "present/camera/camera.h"
#include "present/views/iso_view.h"
#include "test_framework.h"

using goc::game::ModalCancel;
using goc::game::ModalFlags;
using goc::game::ModalLayer;
using goc::game::ModalStack;
using goc::game::ui::QuitDialogWindow;
using goc::game::ui::StripStyle;
using goc::game::ui::WorldStripWindow;
using goc::game::ui::wnd_hit;

namespace {
struct Fc {
    goc::present::Framebuffer fb;
    goc::present::Camera cam;
    goc::game::Selection sel;
    goc::game::FrameContext fc;
    Fc(int w, int h, int s) : fc{fb, cam, s, sel} {
        fb.w = w;
        fb.h = h;
    }
};
constexpr StripStyle kSt = StripStyle::Street;
}  // namespace

// The three layouts: the window fills the screen, the close box and the title
// are where 0x735820 puts them, and the frame answers before the city does.
GOC_TEST(ui24_view_frame_hit_codes_at_each_layout) {
    const std::pair<int, int> kLayouts[] = {{640, 480}, {800, 600}, {1024, 768}};
    for (const auto& layout : kLayouts) {
        const int W = layout.first, H = layout.second;
        const auto code = [W, H](float x, float y) {
            return WorldStripWindow::hit_code(kSt, 1, W, H, x, y);
        };
        const float fw = static_cast<float>(W), fh = static_cast<float>(H);
        EXPECT_EQ(code(14.0f, 9.0f), 400);       // the capture's click
        EXPECT_EQ(code(4.0f, 4.0f), 400);
        EXPECT_EQ(code(28.0f, 20.0f), 400);      // 25 px from the border
        EXPECT_EQ(code(29.0f, 9.0f), 402);
        EXPECT_EQ(code(fw / 2, 12.0f), 402);
        EXPECT_EQ(code(14.0f, 21.0f), 400);      // y + 21 < mouse: the row's last
        EXPECT_EQ(code(14.0f, 22.0f), 100);      // the strip
        EXPECT_EQ(code(4.0f + 24 * 9, 30.0f), 109);
        EXPECT_EQ(code(4.0f + 288, 30.0f), 112);  // the art's end
        EXPECT_EQ(code(4.0f + 289, 30.0f), 11);   // the filler
        EXPECT_EQ(code(fw - 136, 30.0f), 408);    // the message buttons
        EXPECT_EQ(code(fw - 136 + 24 * 4, 30.0f), 412);
        EXPECT_EQ(code(fw - 136 + 24 * 5, 30.0f), 11);
        EXPECT_EQ(code(fw / 2, 46.0f), 9);        // the client
        EXPECT_EQ(code(fw / 2, fh - 8.0f), 9);
        EXPECT_EQ(code(fw / 2, fh - 7.0f), 8);    // the bottom band
        EXPECT_EQ(code(3.0f, fh / 2), 5);
        EXPECT_EQ(code(4.0f, fh / 2), 9);
        EXPECT_EQ(code(fw - 8.0f, fh / 2), 9);
        EXPECT_EQ(code(fw - 7.0f, fh / 2), 6);
        EXPECT_EQ(code(fw / 2, 3.0f), 7);
        EXPECT_EQ(code(2.0f, 2.0f), 1);
        EXPECT_EQ(code(fw - 2, 2.0f), 3);
        EXPECT_EQ(code(2.0f, fh - 2), 2);
        EXPECT_EQ(code(fw - 2, fh - 2), 4);
    }
    // The second tier doubles every term.
    EXPECT_EQ(WorldStripWindow::hit_code(kSt, 2, 1280, 720, 28.0f, 18.0f), 400);
    EXPECT_EQ(WorldStripWindow::hit_code(kSt, 2, 1280, 720, 8.0f, 60.0f), 100);
    EXPECT_EQ(WorldStripWindow::hit_code(kSt, 2, 1280, 720, 640.0f, 92.0f), 9);
    // The Rooftop's strip art is longer: 480 px, no filler before it.
    EXPECT_EQ(WorldStripWindow::hit_code(StripStyle::Rooftop, 1, 640, 480, 480.0f, 30.0f), 119);
    EXPECT_EQ(WorldStripWindow::hit_code(StripStyle::CityPlan, 1, 640, 480, 14.0f, 9.0f), 400);
    // 0x735F80 with +0x2C and +0x30 clear.
    EXPECT_EQ(WorldStripWindow::cursor_for(400), 8);
    EXPECT_EQ(WorldStripWindow::cursor_for(402), 9);
    EXPECT_EQ(WorldStripWindow::cursor_for(5), 9);
    EXPECT_EQ(WorldStripWindow::cursor_for(11), 9);
    EXPECT_EQ(WorldStripWindow::cursor_for(100), 8);
    EXPECT_EQ(WorldStripWindow::cursor_for(408), 8);
    EXPECT_EQ(WorldStripWindow::cursor_for(9), -1);
}

GOC_TEST(ui24_close_box_press_and_the_rest_of_the_frame) {
    goc::game::AppAssets assets;
    int closes = 0, pauses = 0;
    WorldStripWindow::Actions acts;
    acts.pause = [&] { ++pauses; };
    acts.close_box = [&] { ++closes; };
    WorldStripWindow w(assets, kSt, acts);
    w.state.visible = true;
    Fc f(640, 480, 1);
    EXPECT(w.click(f.fc, 14.0f, 9.0f));
    EXPECT_EQ(closes, 1);
    // The title, the edges and the filler swallow the press and do nothing.
    EXPECT(w.click(f.fc, 300.0f, 9.0f));
    EXPECT(w.click(f.fc, 1.0f, 300.0f));
    EXPECT(w.click(f.fc, 638.0f, 300.0f));
    EXPECT(w.click(f.fc, 300.0f, 478.0f));
    EXPECT(w.click(f.fc, 400.0f, 30.0f));
    EXPECT_EQ(closes, 1);
    EXPECT_EQ(pauses, 0);
    EXPECT(w.click(f.fc, 5.0f, 30.0f));   // the strip's first slot
    EXPECT_EQ(pauses, 1);
    EXPECT(!w.click(f.fc, 300.0f, 200.0f));   // the city
    EXPECT(!w.click(f.fc, 5.0f, 46.0f));
    // The cursor over each.
    EXPECT_EQ(w.hit(f.fc, 14.0f, 9.0f), 8);
    EXPECT_EQ(w.hit(f.fc, 300.0f, 9.0f), 9);
    EXPECT_EQ(w.hit(f.fc, 300.0f, 200.0f), -1);
    w.state.visible = false;
    EXPECT(!w.click(f.fc, 14.0f, 9.0f));
    EXPECT_EQ(closes, 1);
}

// The capture: client 124x109 at (260,206), so the window at (256,185); the
// buttons at client (4,73) and (65,73). Stock Buttons.spr: fr 6 and fr 8 are
// 55 wide, fr 0 is 32 tall; TextFont's line is 15; the text takes two lines.
GOC_TEST(ui24_quit_dialog_geometry_matches_the_capture) {
    const auto g = QuitDialogWindow::measure(640, 480, 55, 55, 32, 15, 2);
    EXPECT_EQ(g.cw, 124);
    EXPECT_EQ(g.ch, 109);
    EXPECT_EQ(g.x, 256);
    EXPECT_EQ(g.y, 185);
    EXPECT_EQ(g.yes_x, 4);
    EXPECT_EQ(g.no_x, 65);
    EXPECT_EQ(g.btn_y, 73);
    const auto g800 = QuitDialogWindow::measure(800, 600, 55, 55, 32, 15, 2);
    EXPECT_EQ(g800.x, 336);
    EXPECT_EQ(g800.y, 245);
    const auto g1024 = QuitDialogWindow::measure(1024, 768, 55, 55, 32, 15, 2);
    EXPECT_EQ(g1024.x, 448);
    EXPECT_EQ(g1024.y, 329);
}

namespace {
goc::platform::InputFrame press(float x, float y) {
    goc::platform::InputFrame in;
    in.clicked = true;
    in.click_x = in.mouse_x = x;
    in.click_y = in.mouse_y = y;
    in.lmb_down = true;
    return in;
}
goc::platform::InputFrame held(float x, float y) {
    goc::platform::InputFrame in;
    in.mouse_x = x;
    in.mouse_y = y;
    in.lmb_down = true;
    return in;
}
goc::platform::InputFrame up(float x, float y) {
    goc::platform::InputFrame in;
    in.mouse_x = x;
    in.mouse_y = y;
    return in;
}
}  // namespace

GOC_TEST(ui24_quit_dialog_buttons_keys_and_box) {
    goc::game::AppAssets assets;   // no art: the faces are their 55x30 rects
    QuitDialogWindow d(assets);
    int yes = 0;
    d.on_yes = [&] { ++yes; };
    Fc f(640, 480, 1);
    d.layout(f.fc);
    EXPECT(!d.active());
    EXPECT_EQ(d.hit(f.fc, 10.0f, 10.0f), -1);
    d.raise();
    EXPECT(d.active());
    const auto g = d.geometry();
    const float cx = static_cast<float>(g.x + 4), cy = static_cast<float>(g.y + 21);
    const float yx = cx + static_cast<float>(g.yes_x) + 10;
    const float nx = cx + static_cast<float>(g.no_x) + 10;
    const float by = cy + static_cast<float>(g.btn_y) + 10;
    EXPECT_EQ(d.code_at(1, yx, by), QuitDialogWindow::kYesId);
    EXPECT_EQ(d.code_at(1, nx, by), QuitDialogWindow::kNoId);
    EXPECT_EQ(d.code_at(1, cx + 30, cy + 10), 9);
    EXPECT_EQ(d.code_at(1, static_cast<float>(g.x + 10), static_cast<float>(g.y + 10)), 400);
    EXPECT_EQ(d.code_at(1, static_cast<float>(g.x + 60), static_cast<float>(g.y + 10)), 402);
    EXPECT_EQ(d.code_at(1, 10.0f, 10.0f), 0);
    // The grab's cursors.
    EXPECT_EQ(d.hit(f.fc, yx, by), 8);
    EXPECT_EQ(d.hit(f.fc, static_cast<float>(g.x + 60), static_cast<float>(g.y + 10)), 11);
    EXPECT_EQ(d.hit(f.fc, cx + 30, cy + 10), 10);
    EXPECT_EQ(d.hit(f.fc, 10.0f, 10.0f), 9);

    // A second raise is a no-op (0x62ED40): the drag position would go.
    d.raise();
    EXPECT(d.active());

    // Esc: No, through the modal stack's top layer.
    ModalFlags mf;
    mf.pick_armed = true;
    mf.week_end = true;
    mf.reader_open = true;
    mf.quit_dialog = true;
    const ModalStack st = ModalStack::build(mf);
    EXPECT(st.top() == ModalLayer::QuitDialog);
    ModalCancel mc;
    int street = 0;
    mc.quit_no = [&] { d.cancel(); };
    mc.pick_mode = [&] { ++street; };
    mc.street = [&] { ++street; };
    mc.reader = [&] { ++street; };
    ModalStack::dispatch_cancel(st.top(), mc);
    EXPECT(!d.active());
    EXPECT_EQ(street, 0);
    EXPECT_EQ(yes, 0);

    // RETURN: Yes.
    d.raise();
    d.confirm();
    EXPECT(!d.active());
    EXPECT_EQ(yes, 1);
    d.confirm();              // down: no effect
    EXPECT_EQ(yes, 1);

    // Yes fires on the release, its face shows while held.
    d.raise();
    d.pointer(f.fc, press(yx, by));
    EXPECT(d.active());
    EXPECT(d.face_pressed(QuitDialogWindow::kYesId));
    d.pointer(f.fc, held(yx, by));
    EXPECT_EQ(yes, 1);
    d.pointer(f.fc, up(yx, by));
    EXPECT(!d.active());
    EXPECT_EQ(yes, 2);

    // No, the same.
    d.raise();
    d.pointer(f.fc, press(nx, by));
    EXPECT(d.face_pressed(QuitDialogWindow::kNoId));
    d.pointer(f.fc, up(nx, by));
    EXPECT(!d.active());
    EXPECT_EQ(yes, 2);

    // A press and release inside one frame still counts.
    d.raise();
    {
        auto in = press(yx, by);
        in.lmb_down = false;
        d.pointer(f.fc, in);
    }
    EXPECT(!d.active());
    EXPECT_EQ(yes, 3);

    // 0x5A8D40 reads the release, not the press: off the button, nothing.
    d.raise();
    d.pointer(f.fc, press(yx, by));
    d.pointer(f.fc, up(cx + 30, cy + 10));
    EXPECT(d.active());
    EXPECT_EQ(yes, 3);

    // A press outside the dialog does nothing at all.
    d.pointer(f.fc, press(10.0f, 10.0f));
    d.pointer(f.fc, up(10.0f, 10.0f));
    EXPECT(d.active());

    // The box closes on the press (0x4A5E60).
    d.pointer(f.fc, press(static_cast<float>(g.x + 10), static_cast<float>(g.y + 10)));
    EXPECT(!d.active());
    EXPECT_EQ(yes, 3);

    // The title drags it, on 4-px x steps (0x736110), and raising re-centres.
    d.raise();
    const float tx = static_cast<float>(g.x + 60), ty = static_cast<float>(g.y + 10);
    d.pointer(f.fc, press(tx, ty));
    d.pointer(f.fc, held(tx + 41, ty + 30));
    EXPECT_EQ(d.geometry().y, g.y + 30);
    EXPECT_EQ(d.geometry().x % 4, 0);
    EXPECT(d.geometry().x >= g.x + 36 && d.geometry().x <= g.x + 44);
    d.pointer(f.fc, up(tx + 41, ty + 30));
    EXPECT(d.active());
    d.cancel();
    d.raise();
    EXPECT_EQ(d.geometry().y, g.y);
    d.cancel();
}

// The street's title (0x7074E0 -> 0x70A8A0): the telegram composer's street arm,
// the cell clamped to the map, and zones 0x3E..0x43 read as park (only the title's
// arm has them; 0x60C590's default arm takes them as a plain street).
GOC_TEST(ui24_street_title_is_the_composer_clamped_with_the_park_zones) {
    namespace fs = std::filesystem;
    std::error_code ec;
    const fs::path scene = fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat";
    if (!fs::exists(scene, ec)) { std::printf("  (skipped: no install)\n"); return; }
    std::ifstream f(scene, std::ios::binary);
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f),
                         std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    auto w = std::make_unique<goc::core::World>();
    EXPECT(w->load(secs));
    const auto* grid = w->grid();
    EXPECT(grid != nullptr);
    if (!grid) return;
    const int W = static_cast<int>(grid->width()), H = static_cast<int>(grid->height());
    // Off the map: the nearest cell's line, never the telegram's "Unknown".
    EXPECT(w->street_title_text(-40, -7) == w->street_title_text(0, 0));
    EXPECT(w->street_title_text(5 * W + 9, 5 * H + 9) ==
           w->street_title_text(5 * W - 1, 5 * H - 1));
    EXPECT(w->location_text(-1, 0) == "Unknown");
    int checked = 0, park_only = 0;
    for (int r = 0; r < 5 * H; r += 3) {
        for (int c = 0; c < 5 * W; c += 3) {
            const std::uint32_t zone = grid->block_zone(static_cast<std::size_t>(c / 5) +
                                                        static_cast<std::size_t>(r / 5) *
                                                            static_cast<std::size_t>(W));
            const std::string title = w->street_title_text(c, r);
            if (zone >= 0x3E && zone <= 0x43) {
                EXPECT(title.rfind("In ", 0) == 0);
                ++park_only;
            } else {
                EXPECT(title == w->location_text(c, r));
            }
            ++checked;
        }
    }
    std::printf("  title cells %d, of which zones 0x3E..0x43: %d\n", checked, park_only);
    EXPECT(checked > 100);
    // The street camera's focus sits on its client's centre (0x737F20).
    goc::present::Camera cam;
    cam.set_focus(100.0f, 200.0f);
    float sx = 0.0f, sy = 0.0f;
    cam.world_to_screen(100.0f, 200.0f, 640.0f, 480.0f, sx, sy);
    EXPECT_EQ(sx, 320.0f);
    EXPECT_EQ(sy, 240.0f);
    cam.set_centre_dy(20.0f);
    cam.world_to_screen(100.0f, 200.0f, 640.0f, 480.0f, sx, sy);
    EXPECT_EQ(sy, 260.0f);
}

GOC_TEST(ui24_view_frame_constants) {
    EXPECT_EQ(WorldStripWindow::kBandH, 45);
    EXPECT_EQ(WorldStripWindow::kFrameW, 8);
    EXPECT_EQ(WorldStripWindow::kFrameH, 25);
    EXPECT_EQ(WorldStripWindow::kMsgStripRight, 136);
    EXPECT_EQ(wnd_hit(1, 0, 0, 632, 455, 24, 288, 14.0f, 9.0f), 400);
    EXPECT_EQ(wnd_hit(1, 256, 185, 124, 109, 0, 0, 264.0f, 195.0f), 400);
    EXPECT_EQ(wnd_hit(1, 256, 185, 124, 109, 0, 0, 264.0f, 206.0f), 9);
    EXPECT_EQ(wnd_hit(1, 256, 185, 124, 109, 0, 0, 255.0f, 200.0f), 0);
}
