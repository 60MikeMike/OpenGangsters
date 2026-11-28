// The --qa-script driver (qa_script.h). The parser and the executor
// are app.cpp's former inline blocks, moved verbatim; the executor reaches
// the app only through QaHooks (pick / popup unit / book map) and
// SimCommands' QA verbs.
#include "game/qa_script.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <istream>
#include <sstream>
#include <thread>

#include "core/sim/world.h"
#include "game/cell_info.h"
#include "game/sim_commands.h"
#include "game/world_queries.h"
#include "platform/sdl/sdl_platform.h"
#include "present/camera/camera.h"
#include "present/views/iso_view.h"

namespace goc::game {

std::vector<QaStep> parse_qa_script(std::istream& in) {
    std::vector<QaStep> steps;
    std::string line;
    while (std::getline(in, line)) {
        std::istringstream ls(line);
        std::string op;
        if (!(ls >> op) || op.empty() || op[0] == '#') continue;
        QaStep st;
        if (op == "wait") { st.kind = 0; ls >> st.a; }
        else if (op == "click") { st.kind = 1; ls >> st.a >> st.b; }
        else if (op == "shot") { st.kind = 2; ls >> st.path; }
        else if (op == "move") { st.kind = 3; ls >> st.a >> st.b; }
        else if (op == "down") { st.kind = 10; ls >> st.a >> st.b; }
        else if (op == "up") { st.kind = 11; }
        else if (op == "quit") { st.kind = 4; }
        else if (op == "waitweek") { st.kind = 5; ls >> st.a; }
        else if (op == "type") { st.kind = 6; ls >> st.path; }
        else if (op == "key") { st.kind = 7; ls >> st.path; }
        else if (op == "holdplaque") { st.kind = 8; }
        else if (op == "rclick") { st.kind = 9; ls >> st.a >> st.b; ls.clear(); }
        else if (op == "wheel") { st.kind = 19; ls >> st.a; }
        else if (op == "pan") { st.kind = 22; ls >> st.a >> st.b; }
        else if (op == "dumpblock") { st.kind = 20; ls >> st.a >> st.b; }
        else if (op == "camunit") { st.kind = 21; }
        else if (op == "clickent") { st.kind = 12; ls >> st.path; }
        else if (op == "stall") { st.kind = 13; ls >> st.a; }
        else if (op == "simorder") { st.kind = 14; ls >> st.path >> st.a >> st.b; }
        else if (op == "clickcell") { st.kind = 15; ls >> st.a >> st.b; }
        else if (op == "clickbiz") { st.kind = 16; ls >> st.path; }
        else if (op == "simworks") { st.kind = 17; ls >> st.a >> st.b; }
        else if (op == "clickmap") { st.kind = 18; ls >> st.a >> st.b; }
        else continue;
        steps.push_back(st);
    }
    return steps;
}

void QaScript::load(const std::string& path) {
    std::ifstream qf(path);
    steps_ = parse_qa_script(qf);
    ip_ = 0;
    std::printf("[qa] script %s: %zu steps\n", path.c_str(), steps_.size());
}

void QaScript::step(Frame& f, const QaHooks& hooks) {
    if (!pending()) return;
    QaStep& st = steps_[ip_];
    // Facade-aware aiming shared by clickcell/clickbiz: centre the
    // camera on the fine cell, then probe screen points until the
    // REAL pick (facade alpha-test included) resolves to the same
    // MASTER — a foreground neighbour can otherwise swallow the
    // ground-anchor click. Returns the point via ax/ay (falls back
    // to the screen centre unaimed).
    const auto qa_aim_cell = [&](int fc2, int fr2, float& ax,
                                 float& ay) -> bool {
        // The cell's diamond centre.
        float cvx = 0.0f, cvy = 0.0f;
        present::IsoView::cell_centre_view(fc2, fr2, cvx, cvy);
        f.cam.set_focus(cvx, cvy);
        ax = f.fb_w * 0.5f;
        ay = f.fb_h * 0.5f;
        if (!f.world.grid()) return false;
        const core::Cell* want = f.world.grid()->at(
            static_cast<std::uint32_t>(fc2),
            static_cast<std::uint32_t>(fr2));
        if (want) want = game::resolve_master(*f.world.grid(), *want);
        if (!want) return false;
        for (int dy = 0; dy >= -96; dy -= 8) {
            for (int dx = 0; dx <= 40; dx += 10) {
                for (int sgn = -1; sgn <= 1; sgn += 2) {
                    const float px2 =
                        f.fb_w * 0.5f + sgn * dx * f.cam.zoom();
                    const float py2 =
                        f.fb_h * 0.5f + dy * f.cam.zoom();
                    int pc = 0, pr = 0;
                    if (!hooks.pick_cell(px2, py2, pc, pr))
                        continue;
                    const core::Cell* hit = f.world.grid()->at(
                        static_cast<std::uint32_t>(pc),
                        static_cast<std::uint32_t>(pr));
                    if (hit)
                        hit = game::resolve_master(*f.world.grid(),
                                                   *hit);
                    if (hit && hit->fine_col == want->fine_col &&
                        hit->fine_row == want->fine_row) {
                        ax = px2;
                        ay = py2;
                        return true;
                    }
                }
            }
        }
        return false;
    };
    if (st.kind == 0) {
        if (wait_ == 0) wait_ = std::max(1, st.a);
        if (--wait_ == 0) ++ip_;
    } else if (st.kind == 1) {
        f.in.clicked = true;
        f.in.click_x = static_cast<float>(st.a);
        f.in.click_y = static_cast<float>(st.b);
        mouse_latched_ = true;
        mouse_x_ = f.in.click_x;
        mouse_y_ = f.in.click_y;
        std::printf("[qa] click %d,%d\n", st.a, st.b);
        ++ip_;
    } else if (st.kind == 3) {
        mouse_latched_ = true;
        mouse_x_ = static_cast<float>(st.a);
        mouse_y_ = static_cast<float>(st.b);
        std::printf("[qa] move %d,%d\n", st.a, st.b);
        ++ip_;
    } else if (st.kind == 10) {
        // "down": a real press (click event) whose held state
        // persists until "up" — the §1 drag-latch feed.
        f.in.clicked = true;
        f.in.click_x = static_cast<float>(st.a);
        f.in.click_y = static_cast<float>(st.b);
        mouse_latched_ = true;
        mouse_x_ = f.in.click_x;
        mouse_y_ = f.in.click_y;
        lmb_latched_ = true;
        std::printf("[qa] down %d,%d\n", st.a, st.b);
        ++ip_;
    } else if (st.kind == 11) {
        lmb_latched_ = false;   // release edge this frame
        std::printf("[qa] up\n");
        ++ip_;
    } else if (st.kind == 4) {
        std::printf("[qa] quit\n");
        f.running = false;
        ++ip_;
    } else if (st.kind == 5) {
        if (f.world.week() >= static_cast<std::uint32_t>(st.a)) {
            std::printf("[qa] waitweek %d reached\n", st.a);
            ++ip_;
        }
    } else if (st.kind == 6) {
        std::string typed = st.path;
        for (char& c : typed)
            if (c == '_') c = ' ';
        f.in.text += typed;
        std::printf("[qa] type %s\n", st.path.c_str());
        ++ip_;
    } else if (st.kind == 7) {
        if (st.path == "backspace") f.in.backspace = true;
        if (st.path == "enter") f.in.enter = true;
        // "tab" = the QA-only book toggle (no real key opens the
        // book mid-week; InputFrame::qa_book_toggle).
        if (st.path == "tab") f.in.qa_book_toggle = true;
        if (st.path == "left") f.in.keys.push_back(platform::Key::Left);
        if (st.path == "right")
            f.in.keys.push_back(platform::Key::Right);
        if (st.path == "home") f.in.keys.push_back(platform::Key::Home);
        if (st.path == "end") f.in.keys.push_back(platform::Key::End);
        if (st.path == "insert") f.in.keys.push_back(platform::Key::Insert);
        if (st.path == "pageup") f.in.keys.push_back(platform::Key::PageUp);
        if (st.path == "f1") f.in.keys.push_back(platform::Key::F1);
        if (st.path == "f2") f.in.keys.push_back(platform::Key::F2);
        if (st.path == "f3") f.in.keys.push_back(platform::Key::F3);
        if (st.path == "f4") f.in.keys.push_back(platform::Key::F4);
        // The Organizer upper section keys (F7 = City
        // Maps full spread) become scriptable like F1-F4.
        // f5 = the retail F5 (street reader category 0 / the
        // book's Newspaper section) — no quick slot any more.
        if (st.path == "f5") f.in.keys.push_back(platform::Key::F5);
        if (st.path == "f6") f.in.keys.push_back(platform::Key::F6);
        if (st.path == "f7") f.in.keys.push_back(platform::Key::F7);
        if (st.path == "f8") f.in.keys.push_back(platform::Key::F8);
        if (st.path == "kp5")
            f.in.keys.push_back(platform::Key::NumPad5);
        if (st.path == "altenter") f.in.fullscreen_toggle = true;
        if (st.path == "escape") f.in.escape = true;
        // "space" = the Space key (the book map level: no
        // longer a pause — retail pauses on P only).
        if (st.path == "space") f.in.space = true;
        std::printf("[qa] key %s\n", st.path.c_str());
        ++ip_;
    } else if (st.kind == 8) {
        hold_plaque_ = true;
        std::printf("[qa] holdplaque\n");
        ++ip_;
    } else if (st.kind == 13) {
        // Synthetic main-thread stall (busy-watch QA): the frame
        // loop stops pumping for st.a ms — exactly what a scene
        // load/big save does — so the watchdog path is exercised
        // end-to-end (detect > 500 ms, animate, restore on resume).
        std::printf("[qa] stall %d ms\n", st.a);
        std::this_thread::sleep_for(
            std::chrono::milliseconds(std::max(0, st.a)));
        ++ip_;
    } else if (st.kind == 9) {
        // rider: "rclick [X Y]" — the bare
        // form keeps the coordinate-less disarm semantics; with
        // coordinates the press lands at X,Y like a real RMB
        // press (the MEN-spinner decrement and the boss-card pay
        // -$5 read in.click_x/click_y).
        f.in.right_clicked = true;
        if (st.a > 0 || st.b > 0) {
            f.in.click_x = static_cast<float>(st.a);
            f.in.click_y = static_cast<float>(st.b);
            mouse_latched_ = true;
            mouse_x_ = f.in.click_x;
            mouse_y_ = f.in.click_y;
            std::printf("[qa] rclick %d,%d\n", st.a, st.b);
        } else {
            std::printf("[qa] rclick\n");
        }
        ++ip_;
    } else if (st.kind == 19) {
        // rider: "wheel N" — N wheel detents
        // (+up/-down) through the real zoom path (in.zoom_mul,
        // the RA3-03 1.1^delta model).
        f.in.zoom_mul *= std::pow(1.1f, static_cast<float>(st.a));
        std::printf("[qa] wheel %d\n", st.a);
        ++ip_;
    } else if (st.kind == 22) {
        // "pan DX DY" — one frame of drag-pan deltas on
        // the real in.pan_x/pan_y feed (what an RMB-drag / held
        // arrow produces); the book map and street view consumers
        // both read it, so map panning is auditable headless.
        f.in.pan_x += static_cast<float>(st.a);
        f.in.pan_y += static_cast<float>(st.b);
        std::printf("[qa] pan %d,%d\n", st.a, st.b);
        ++ip_;
    } else if (st.kind == 20) {
        // diagnostic: "dumpblock BX BY" — print the
        // block's 25 cells (type / master / knownness / business)
        // for coordinate identification; nothing is graded off
        // this (the l12 clickcell-probe convention).
        if (f.world.grid()) {
            const int hg = human_gang_idx(f.world);
            for (int sr = 0; sr < 5; ++sr)
                for (int sc = 0; sc < 5; ++sc) {
                    const auto fc2 = static_cast<std::uint32_t>(
                        st.a * 5 + sc);
                    const auto fr2 = static_cast<std::uint32_t>(
                        st.b * 5 + sr);
                    const core::Cell* c = f.world.grid()->at(fc2, fr2);
                    if (!c) continue;
                    const core::Cell* m =
                        game::resolve_master(*f.world.grid(), *c);
                    std::printf(
                        "[qa] block %d,%d cell %u,%u type %u "
                        "master %u,%u(%u) biz %d known %d racket %d "
                        "runner %d\n",
                        st.a, st.b, fc2, fr2, unsigned{c->type},
                        unsigned{m->fine_col}, unsigned{m->fine_row},
                        unsigned{m->type}, m->is_business() ? 1 : 0,
                        m->known_to(hg) ? 1 : 0,
                        int{m->racket_gang}, int{m->runner_gang});
                }
        }
        ++ip_;
    } else if (st.kind == 21) {
        // Evidence aid: camera onto the popup unit + its
        // cell in a [qa] line (bark-smoke staging; camera only).
        const std::size_t u =
            hooks.popup_unit();
        if (u != SIZE_MAX) {
            const core::Entity& e = f.world.entities().all()[u];
            // His map point.
            float uvx = 0.0f, uvy = 0.0f;
            present::IsoView::cell_to_view(e.fine_col, e.fine_row, e.sub_x,
                                           e.sub_y, uvx, uvy);
            f.cam.set_focus(uvx, uvy);
            std::printf("[qa] camunit -> unit %zu at cell %u,%u%s\n",
                        u, unsigned{e.fine_col}, unsigned{e.fine_row},
                        e.on_map() ? "" : " (off-map)");
        } else {
            std::printf("[qa] camunit: no unit\n");
        }
        ++ip_;
    } else if (st.kind == 14) {
        // simorder: direct order issue for the writer evidence
        // (rides the same unit pick as the popup actions).
        // "-1 -1" = the last clickcell/clickbiz target.
        const int tc = st.a >= 0 ? st.a : last_cc_;
        const int tr = st.b >= 0 ? st.b : last_cr_;
        const std::size_t u =
            hooks.popup_unit();
        if (u != SIZE_MAX && tc >= 0 && tr >= 0) {
            core::Order o;
            o.kind = st.path == "explore"
                         ? core::OrderKind::Explore
                     : st.path == "extort"
                         ? core::OrderKind::ExtortBusiness
                     : st.path == "collect"
                         ? core::OrderKind::CollectProtection
                     : st.path == "bribe"
                         ? core::OrderKind::BribePerson
                     : st.path == "bomb"
                         ? core::OrderKind::BombBusiness
                     : st.path == "assault"
                         ? core::OrderKind::AssaultPerson
                         : core::OrderKind::GoTo;
            o.dest_col = static_cast<std::uint16_t>(tc);
            o.dest_row = static_cast<std::uint16_t>(tr);
            bool ok = true;
            if (o.kind == core::OrderKind::BombBusiness) {
                // Detonation smoke: the bomb exec refuses
                // -6 on an empty armoury slot; stock one first so
                // the plant machine runs to the blast.
                const std::size_t hg = human_gang_slot(f.world);
                // S28 (main's approval): the bomb stock is the +0x340 word,
                // kArmoryBomb (0x4D2950 @0x4D2CE1), not slot 4.
                if (f.world.armory(hg)[core::World::kArmoryBomb] <= 0) {
                    const bool bought =
                        hooks.cmd != nullptr &&
                        hooks.cmd
                            ->qa_stock_armory(
                                {static_cast<std::uint32_t>(hg),
                                 core::World::kArmoryBomb})
                            .ok;
                    std::printf("[qa] simorder bomb: armoury %s\n",
                                bought ? "stocked (+1 bomb)"
                                       : "buy FAILED (funds?)");
                }
            }
            if (o.kind == core::OrderKind::AssaultPerson ||
                o.kind == core::OrderKind::BribePerson) {
                // Refusal-voice lane / wave-18 assault-voice
                // lane: the nearest live non-police civilian to
                // FC,FR becomes the target. Bribe authors a
                // deliberately unaffordable price so the exchange
                // hits the retail -7 funds gate (0x5BBEE0
                // NotEnoughMoney) deterministically; assault leaves
                // money untouched (the beating needs no price).
                const auto& all = f.world.entities().all();
                std::size_t best = SIZE_MAX;
                long bd = -1;
                for (std::size_t i = 0; i < all.size(); ++i) {
                    const core::Entity& p = all[i];
                    if (p.kind != core::EntityKind::Person ||
                        !p.alive || !p.on_map() || p.gang >= 0)
                        continue;
                    if (p.raw_tag >= 17 && p.raw_tag <= 20)
                        continue;   // police
                    const long dx = static_cast<long>(p.fine_col) - tc;
                    const long dy = static_cast<long>(p.fine_row) - tr;
                    const long d = dx * dx + dy * dy;
                    if (bd < 0 || d < bd) { bd = d; best = i; }
                }
                if (best == SIZE_MAX) {
                    ok = false;
                } else {
                    o.target_index1 =
                        static_cast<std::uint32_t>(best) + 1;
                    if (o.kind == core::OrderKind::BribePerson)
                        o.money = 10000000;   // > any stock treasury
                }
            }
            if (ok) {
                // QA-ONLY: the scripted live issue (no planning
                // routing — the evidence ops expect it at once).
                // (SimCommands::qa_issue_order_now)
                if (hooks.cmd != nullptr)
                    hooks.cmd->qa_issue_order_now(
                        {static_cast<std::uint32_t>(
                             human_gang_slot(f.world)),
                         static_cast<std::uint32_t>(u), o});
                std::printf("[qa] simorder %s %d %d -> unit %zu\n",
                            st.path.c_str(), tc, tr, u);
            } else {
                std::printf("[qa] simorder %s: no target person\n",
                            st.path.c_str());
            }
        } else {
            std::printf("[qa] simorder %s: no free unit/target\n",
                        st.path.c_str());
        }
        ++ip_;
    } else if (st.kind == 15) {
        // clickcell FC FR: centre the camera on the fine cell and
        // click it through the facade-aware aim — the clickent
        // aiming aid for CELLS (evidence: scripted venues).
        // "-1 -1" = the last clickcell/clickbiz target.
        const int tc = st.a >= 0 ? st.a : last_cc_;
        const int tr = st.b >= 0 ? st.b : last_cr_;
        float ax = 0.0f, ay = 0.0f;
        const bool aimed = qa_aim_cell(tc, tr, ax, ay);
        f.in.clicked = true;
        f.in.click_x = ax;
        f.in.click_y = ay;
        mouse_latched_ = true;
        mouse_x_ = f.in.click_x;
        mouse_y_ = f.in.click_y;
        last_cc_ = tc;
        last_cr_ = tr;
        std::printf("[qa] clickcell %d,%d%s\n", tc, tr,
                    aimed ? "" : " (unaimed)");
        ++ip_;
    } else if (st.kind == 16) {
        // clickbiz unknown|known: the popup evidence aid.
        const int hg = human_gang_idx(f.world);
        const core::Cell* best = nullptr;
        float bd = 0.0f;
        if (f.world.grid()) {
            for (const core::Cell& c : f.world.grid()->cells()) {
                if (!c.is_business()) continue;
                if (c.master_col != 0xFFFF || c.master_row != 0xFFFF)
                    continue;
                const bool known =
                    c.known_to(hg) || c.racket_gang == hg ||
                    c.runner_gang == hg;
                if (st.path == "centre") {
                    // Unknown business that IS its block's centre
                    // master (the scout evidence target: the W3
                    // block-centre check resolves to it).
                    if (known) continue;
                    const core::Cell* bc = f.world.grid()->at(
                        (c.fine_col / 5u) * 5u + 2u,
                        (c.fine_row / 5u) * 5u + 2u);
                    if (bc)
                        bc = game::resolve_master(*f.world.grid(), *bc);
                    if (!bc || bc->fine_col != c.fine_col ||
                        bc->fine_row != c.fine_row)
                        continue;
                } else if ((st.path == "known") != known) {
                    continue;
                }
                // Distance from the cell's diamond centre.
                float cvx = 0.0f, cvy = 0.0f;
                present::IsoView::cell_centre_view(c.fine_col, c.fine_row,
                                                   cvx, cvy);
                const float ddx = cvx - f.cam.x();
                const float ddy = cvy - f.cam.y();
                const float d = ddx * ddx + ddy * ddy;
                if (!best || d < bd) {
                    best = &c;
                    bd = d;
                }
            }
        }
        if (best) {
            float ax = 0.0f, ay = 0.0f;
            const bool aimed = qa_aim_cell(
                static_cast<int>(best->fine_col),
                static_cast<int>(best->fine_row), ax, ay);
            f.in.clicked = true;
            f.in.click_x = ax;
            f.in.click_y = ay;
            mouse_latched_ = true;
            mouse_x_ = f.in.click_x;
            mouse_y_ = f.in.click_y;
            last_cc_ = static_cast<int>(best->fine_col);
            last_cr_ = static_cast<int>(best->fine_row);
            std::printf("[qa] clickbiz %s -> cell %u,%u (mask %u)%s\n",
                        st.path.c_str(), best->fine_col,
                        best->fine_row, best->known_mask,
                        aimed ? "" : " (unaimed)");
        } else {
            std::printf("[qa] clickbiz %s: no match\n",
                        st.path.c_str());
        }
        ++ip_;
    } else if (st.kind == 17) {
        // simworks: plant a construction site for the paper pass.
        const int tc = st.a >= 0 ? st.a : last_cc_;
        const int tr = st.b >= 0 ? st.b : last_cr_;
        // (SimCommands::qa_plant_works: state 4 new construction,
        // 3 weeks, on the cell's master + the W19-6 under-works mask.)
        if (tc >= 0 && tr >= 0 && hooks.cmd != nullptr &&
            hooks.cmd
                ->qa_plant_works({static_cast<std::uint32_t>(tc),
                                  static_cast<std::uint32_t>(tr)})
                .ok) {
            std::printf("[qa] simworks %d,%d (construction site)\n",
                        tc, tr);
        } else {
            std::printf("[qa] simworks: no cell\n");
        }
        ++ip_;
    } else if (st.kind == 18) {
        // clickmap FC FR: click the BOOK's right-page city map at
        // the projected page position of a fine cell — the exact
        // inverse of the map-click handler's screen_to_cell, so
        // the synthesized click travels the real staging path
        // (armed-order stage/deny, recentre otherwise). "-1 -1" =
        // the last clickcell/clickbiz target. Test-only surface
        // (the wave-9 target-gate evidence aid).
        const int tc = st.a >= 0 ? st.a : last_cc_;
        const int tr = st.b >= 0 ? st.b : last_cr_;
        float mx = 0.0f, my = 0.0f;
        if (tc >= 0 && tr >= 0 && hooks.book_map_point &&
            hooks.book_map_point(tc, tr, mx, my)) {
            f.in.clicked = true;
            f.in.click_x = mx;
            f.in.click_y = my;
            mouse_latched_ = true;
            mouse_x_ = f.in.click_x;
            mouse_y_ = f.in.click_y;
            last_cc_ = tc;
            last_cr_ = tr;
            std::printf("[qa] clickmap %d,%d -> %.0f,%.0f\n", tc, tr,
                        f.in.click_x, f.in.click_y);
        } else {
            std::printf("[qa] clickmap: book map not up\n");
        }
        ++ip_;
    } else if (st.kind == 12) {
        // clickent rival|civ|law|own: jump the camera onto the nearest
        // matching on-map person (world distance from the current
        // focus) and click its projected plot point — the same
        // anchor the armed pick uses. The click still travels the
        // real world-click path.
        const auto& all = f.world.entities().all();
        const int human = human_gang_idx(f.world);
        std::size_t bi = SIZE_MAX;
        float bd = 0.0f, bwx = 0.0f, bwy = 0.0f;
        for (std::size_t i = 0;
             i < all.size() && f.fb_w > 0 && f.fb_h > 0; ++i) {
            const core::Entity& t = all[i];
            if (t.kind != core::EntityKind::Person || !t.on_map())
                continue;
            const bool law = t.raw_tag >= 17 && t.raw_tag <= 20;
            bool match = false;
            if (st.path == "rival")
                match = !law && t.gang >= 0 && t.gang != human;
            else if (st.path == "civ")
                match = !law && t.gang < 0;
            else if (st.path == "law")
                match = law;
            else if (st.path == "own") {
                // One of the player's men the street draws (a
                // single-level cell), for the Order Box evidence script.
                const core::Cell* oc =
                    f.world.grid() ? f.world.grid()->at(t.fine_col, t.fine_row)
                                   : nullptr;
                match = human >= 0 && t.gang == human &&
                        (t.raw_tag == 28 || t.raw_tag == 29 ||
                         t.raw_tag == 31) &&
                        oc != nullptr && oc->levels.size() <= 1;
            }
            if (!match) continue;
            // Aim at his map point (on his drawn body, 38 px above
            // his feet): the armed pick since 9b0e4229 takes the man drawn
            // under the press, and the old cell_to_iso + (48, 16) aimed 48 px
            // left of and 65 px below his cell's centre.
            float wx = 0.0f, wy = 0.0f;
            present::IsoView::cell_to_view(t.fine_col, t.fine_row, t.sub_x,
                                           t.sub_y, wx, wy);
            const float ddx = wx - f.cam.x();
            const float ddy = wy - f.cam.y();
            const float d = ddx * ddx + ddy * ddy;
            if (bi == SIZE_MAX || d < bd) {
                bi = i;
                bd = d;
                bwx = wx;
                bwy = wy;
            }
        }
        if (bi != SIZE_MAX) {
            f.cam.set_focus(bwx, bwy);   // scroll onto the target
            f.in.clicked = true;
            f.in.click_x = f.fb_w * 0.5f;
            f.in.click_y = f.fb_h * 0.5f;
            mouse_latched_ = true;
            mouse_x_ = f.in.click_x;
            mouse_y_ = f.in.click_y;
            std::printf("[qa] clickent %s -> entity %zu at world "
                        "%.0f,%.0f\n",
                        st.path.c_str(), bi, bwx, bwy);
        } else {
            std::printf("[qa] clickent %s: no match\n",
                        st.path.c_str());
        }
        ++ip_;
    } else {
        shot_path_ = st.path;
        ++ip_;
    }
}

void QaScript::apply_latches(platform::InputFrame& in) const {
    if (mouse_latched_) {
        in.mouse_x = mouse_x_;
        in.mouse_y = mouse_y_;
    }
    if (lmb_latched_) in.lmb_down = true;
}

}  // namespace goc::game
