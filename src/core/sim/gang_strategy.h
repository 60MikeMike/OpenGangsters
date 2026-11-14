// The gang-AI task tree (and §5).
//
// Retail anchors:
//   0x677B40  SetRoot: destroys the old root, zeroes the 61 active flags,
//             news the root task. The root is always 49 Win Game (init
//             0x6CC190, succession 0x6D1410).
//   0x674590  GangTask ctor: active[type] = 1; payload init per type; the
//             serial is bumped first for the byte_7B9F60 set.
//   0x6744A0  GangTask dtor: active[type] = 0, even with a second task of the
//             type alive (only types 1 and 15 are ever duplicated).
//   0x6773F0  Execute: run the children (0 = destroy them all and clear
//             +0x44; 2 = destroy that child and compact; 1 = keep), then if
//             (+0x44 or a child finished) and !+0x46 return children ? 1 : 2,
//             else dispatch the type's handler.
//   0x677970  HasDescendantOfType (children only, not the task itself).
//
// The handlers live in World::run_weekly_gang_ai (core/sim/world.cpp), which
// passes one callback to execute(). The tree persists from week to week and
// round-trips in the GOCS v56 tail. Retail's own save carries it too
// (0x674960: +0x1C, +0x18, +4, +0x44, +0x46, +0x40, +8, the child count).
#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <vector>

namespace goc::core {

struct GangStrategy;

struct GangTask {
    std::uint8_t type = 0;      // +4
    std::int32_t p8 = 0;        // +8 payload (goal, target, blocks word)
    std::int32_t pC = 0;        // +0xC payload (14's current blocks)
    std::uint32_t serial = 0;   // +0x1C
    std::int32_t prio40 = 0;    // +0x40, copied into every emitted order
    bool planned = false;       // +0x44
    bool force = false;         // +0x46
    std::vector<std::unique_ptr<GangTask>> children;   // +0x48, at most 20

    bool has_descendant(std::uint8_t t) const {   // 0x677970
        for (const auto& c : children)
            if (c->type == t || c->has_descendant(t)) return true;
        return false;
    }
};

struct GangStrategy {
    static constexpr std::size_t kMaxChildren = 20;

    std::uint32_t serial_ctr = 0;        // +8
    std::array<std::uint8_t, 61> active{};   // +0xC
    std::unique_ptr<GangTask> root;      // +0x4C

    // The handler returns the retail 0 / 1 / 2.
    using Handler = std::function<int(GangTask&)>;

    // 0x674590: the byte_7B9F60 set takes a fresh serial.
    static bool bumps_serial(std::uint8_t t) {
        return t == 1 || t == 22 || t == 23 || t == 24 || t == 29 || t == 31 ||
               t == 40 || t == 47 || t == 49 || (t >= 53 && t <= 59);
    }

    std::unique_ptr<GangTask> make(std::uint8_t type) {
        auto t = std::make_unique<GangTask>();
        t->type = type;
        if (type >= 26 && type <= 29) t->p8 = 15;   // payload byte +8
        if (type < active.size()) active[type] = 1;
        if (bumps_serial(type)) ++serial_ctr;
        t->serial = serial_ctr;
        return t;
    }

    // 0x6744A0, recursive through the children's scalar dtors.
    void destroy(std::unique_ptr<GangTask> t) {
        if (!t) return;
        for (auto& c : t->children) destroy(std::move(c));
        if (t->type < active.size()) active[t->type] = 0;
    }

    // 0x677B40.
    void set_root(std::uint8_t type) {
        destroy(std::move(root));
        active.fill(0);
        root = make(type);
    }

    // 0x6773F0.
    int execute(GangTask& t, const Handler& handler) {
        bool child_done = false;
        for (std::size_t i = 0; i < t.children.size();) {
            const int r = execute(*t.children[i], handler);
            if (r == 0) {
                for (auto& c : t.children) destroy(std::move(c));
                t.children.clear();
                t.planned = false;
                break;
            }
            if (r == 2) {
                destroy(std::move(t.children[i]));
                t.children.erase(t.children.begin() +
                                 static_cast<std::ptrdiff_t>(i));
                t.planned = false;
                child_done = true;
                // Retail's `++v10` runs after the compaction too, so the
                // child that slid into this slot waits for the next pass.
            }
            ++i;
        }
        if ((t.planned || child_done) && !t.force)
            return t.children.empty() ? 2 : 1;
        return handler(t);
    }

    // 0x4010DC: adopt inline, capped at 20 (a full task destroys the child).
    bool adopt(GangTask& parent, std::unique_ptr<GangTask> child) {
        if (parent.children.size() >= kMaxChildren) {
            destroy(std::move(child));
            return false;
        }
        parent.children.push_back(std::move(child));
        return true;
    }
};

}  // namespace goc::core
