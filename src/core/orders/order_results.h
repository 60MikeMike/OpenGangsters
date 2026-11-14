// The order-result log and the boss-report text.
//
// Producer: every order end that reports runs 0x6D9CA0 (gate gang+8 & 0x20,
// the human gangs) -> 0x437DC0, which appends ONE type-0 node to the event
// log dword_7C0038 (type 7 when the reporter's gang is not the local gang
// city+1285): node +0 = the reporter's id (+0x40), payload {+0 the order
// copy, +4 the result code, +8 n, +0xC n x {id, name bytes}} (a5, the
// person list), the cell from the reporter +4/+6. A second report for the
// same order merges into the node (the code rule below; the person lists
// union). The log is emptied at every week end (0x437D70).
//
// Consumer: 0x439B30 composes the current node's line from the 13
// Data\LastWeekReport strings at +0x3F4 (0x437A50) for the reports book's
// order page (0x4ADB50 / 0x4AEF30, gang page tab t1 = 0x4ACFF0 + 0x4ADB50).
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "core/orders/orders.h"

namespace goc::core {

// The result codes as the producers pass them (0x4C7DE0 / 0x49B700 /
// 0x4BEF30 / 0x75C870 / the sweep reporters) — the index of the
// LastWeekReport line 0x439B30 prints (code 4 prints line 12).
enum OrderResultCode : std::uint8_t {
    kResultFailed = 0,        // "We failed boss."
    kResultCompleted = 1,     // "Job completed boss."
    kResultOutOfTime = 2,     // "We ran out of time." (0x4C7DE0's default v2)
    kResultOutnumbered = 3,
    kResultReporterDead = 4,  // 0x4C7DE0 v2 = 4 (person +0x24 & 0x38000000)
    kResultRefused = 5,       // "%s refused to pay." (the person list)
    kResultHurt = 6,          // "%s got hurt." (the reporter)
    kResultArrested = 7,      // "%s was arrested." (the reporter, +0x84 & 0x80)
    kResultCancelled = 8,
    kResultNoTakers = 9,
    kResultDidntMakeIt = 10,
    kResultLaughed = 11,      // "%s laughed at you boss." (the person list)
};

struct OrderResult {
    std::uint32_t reporter_index1 = 0;   // node +0 (the reporter, index + 1)
    std::int8_t gang = -1;               // the reporter's gang (type 0 / 7)
    OrderKind kind = OrderKind::Stand;   // the order copy's kind
    std::uint8_t code = kResultFailed;   // payload +4
    std::uint16_t dest_col = 0xFFFF, dest_row = 0xFFFF;   // the order's cell
    std::vector<std::uint32_t> names_index1;   // payload +0xC (a5) persons
    // The order copy's +24 target person (0x4AF560 L149-151), GOCS v59.
    std::uint32_t target_index1 = 0;
};

// 0x437DC0's merge of a second report into an existing node's code
// (the v10 = payload+4 arm before its LABEL_24): equal -> kept; a completed node takes any later
// code (a failure included); a failed node keeps "failed" against a later
// "completed" but takes a specific reason; a specific reason (2..12) sticks.
inline std::uint8_t merge_order_result_code(std::uint8_t old_code,
                                            std::uint8_t new_code) {
    if (new_code == old_code) return old_code;
    if (old_code == kResultCompleted) return new_code;
    if (old_code != kResultFailed) return old_code;
    return new_code == kResultCompleted ? std::uint8_t{kResultFailed}
                                        : new_code;
}

// The %s fill of a LastWeekReport line (retail sprintf with one string).
inline std::string order_result_fill(const std::string& fmt,
                                     const std::string& arg) {
    const std::size_t p = fmt.find("%s");
    if (p == std::string::npos) return fmt;
    return fmt.substr(0, p) + arg + fmt.substr(p + 2);
}

// 0x439B30 OrdersBook_FormatCurrentText: the line for one node. `lines` =
// the 13 LastWeekReport strings (missing slots print empty); `name` maps a
// person index1 to its "%s %s" two-part name (vt+0x70(15) vt+0x74(15)),
// empty when the person is gone; `cursor` = the person-list cursor +0x328
// (clamped to the list like @0x439BC6). Codes 12+ leave the buffer as it
// was (the default arm): empty here.
// Recorded reduction: retail's 5/11 arm prints line 2 for a listed person
// whose +0x28 bit 7 is set; the recode does not model that byte.
inline std::string format_order_result(
    const OrderResult& r, const std::vector<std::string>& lines,
    const std::function<std::string(std::uint32_t)>& name,
    std::size_t cursor = 0) {
    const auto line = [&](std::size_t i) -> std::string {
        return i < lines.size() ? lines[i] : std::string();
    };
    switch (r.code) {
        case 0: case 1: case 2: case 3: case 8: case 9: case 10:
            return line(r.code);
        case 4:
            return line(12);   // sprintf(+0x424) = the 13th line, no args
        case 5:
        case 11: {
            const std::size_t n = r.names_index1.size();
            if (cursor >= n && n) cursor = n - 1;
            const std::uint32_t who = n ? r.names_index1[cursor] : 0;
            const std::string nm = who ? name(who) : std::string();
            return order_result_fill(line(r.code),
                                     nm.empty() ? std::string("A DEAD MAN")
                                                : nm);
        }
        case 6:
        case 7:
            return order_result_fill(line(r.code), name(r.reporter_index1));
        default:
            return std::string();
    }
}

}  // namespace goc::core
