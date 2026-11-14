// Planning-book authored-layout constants + pure state helpers (wave 23).
//
// Sources: the machine-extracted retail record dumps
// (et al. — every record carries BOTH
// the 640-space and 800-space berths straight from the .data tables at
// 0x7A5AC0/0x7AA7B0 etc.), [MSS] §2-§7, and
// (the planning-book retail spec). Pure data/predicates only —
// unit-tested by tests/test_planning_book.cpp.
#pragma once

#include <utility>

namespace goc::game::ui {

// ---- spine bookmark clips (strip t7, rec 0x7A62E8/0x7AAFD8) ----
// sp_resources.spr fr0 = the capsule BASE (three plain circles baked:
// the idle look, ref4); fr1+i = the red-ring LIT faces ("this section is
// open" — ref3 shows exactly one lit while the hire page is up); fr4+i =
// the dim covers (disabled state; unused by the recode's always-live
// clips). Berths: base (256,287)@640, items base+t7 offsets
// {7,50}/{8,83}/{8,115} -> (263,337)/(264,370)/(264,402).
inline int kBmBaseX = 256, kBmBaseY = 287;
inline int kBmItemX[3] = {263, 264, 264};
inline int kBmItemY[3] = {337, 370, 402};

// Lit-state truth table (row 1): a clip's red-ring face draws
// ONLY while the section it opens is up. (rec
// 0x7A62E8 ids 739-741, the +15068..70 latches): clip 0 = Pool (right
// page 5, the Hoods page), clip 1 = Vehicles (the Resources page with its
// vehicle section up, +15121), clip 2 = Weapons (the weapon section,
// +15071). res_section: 0 none, 1 weapons, 2 vehicles. (The old wiring —
// clip 0 resources, clip 1 objectives, a dead gun clip — misread
// §5.5; nothing opens the objectives page from the spine, F4.)
inline constexpr bool bookmark_lit(int idx, int right_mode, int res_section) {
    return (idx == 0 && right_mode == 5) ||
           (idx == 1 && right_mode == 10 && res_section == 2) ||
           (idx == 2 && right_mode == 10 && res_section == 1);
}

// Spine top plate (piece3 rec 0x7A62DA: fr99 normal / fr100 lit): the
// order-sheet medallion lights while the orders panel is open.
inline int kSpineX = 257, kSpineY = 285;
inline constexpr unsigned spine_plate_fr(bool book_open) {
    return book_open ? 100u : 99u;
}

// ---- the person card (Team Details Panel, W-B) ----
// The authored plate family (records from view3_layout.txt):
// - card plate LieutLeft1 fr29 (210x125) at (45,38) — rec 0x7A5AD6 L254:
//   banner strip + 3-row ruled name box + portrait pane (left) + baked
//   hat/revolver/truck count-icon band + dial ring + 6th money box.
// - the member portrait, then the photo slip LieutLeft1 fr1 (77x80 at 640,
//   100x92 at 800, baked paperclip) OVER it (0x46FD00 L257-258).
// - TIME DIAL pieceN LieutLeft1 fr30+state at (216,65) — rec 0x7A5AE6
//   L260: 13 authored states, fr30 empty .. fr42 full red ("fills with
//   red as the week is allocated"; the [MSS] §4.1 "portrait
//   plate" label was a mislabel — fr30-42 are the dial fill ladder).
// - money plate LieutLeft1 fr65 at (204,129) + $pay/$demand rows at
//   (208,132)/(208,146) (recs 0x7A5B56/0x7A5B6A; red when the demand
//   outstrips the pay).
// - name rows at (120,63/78/93), banner (62,46) = the TEAM name
//   (34: team name above the member's own; no rank word).
// - count digits (139/179/218,111) 18x13 on the baked icon band:
//   hoods / weapons / vehicles.
inline int kCardPlateX = 45, kCardPlateY = 38;
inline int kCardSlipX = 37, kCardSlipY = 58;
inline int kCardPortX = 47, kCardPortY = 62, kCardPortS = 64;
inline int kCardDialX = 216, kCardDialY = 65;
inline int kCardBannerX = 62, kCardBannerY = 46;
inline int kCardNameX = 120;
inline int kCardNameY[3] = {63, 78, 93};
inline int kCardDigitX[3] = {139, 179, 218};
inline int kCardDigitY = 111;
inline int kCardMoneyPlateX = 204, kCardMoneyPlateY = 129;
inline int kCardPayX = 208, kCardPayY = 132, kCardDemandY = 146;

// The time-dial state 0..12 (0x5FF5E0 L320-324, the twin
// 0x602FE0) from the team's +0x174 GroupTime share t (World::team_time_used):
// min(12, (13 * ((t << 6) / (weekLen / 60))) >> 6), at least 1 when t != 0;
// weekLen = city +0x86E4 = 720000 sim-ms. The dial reaches 12 at the
// 12000 full-week share ("the Lieutenant cannot accept any further
// orders", /37).
inline constexpr int card_dial_state(int t, int week_len = 720000) {
    if (t <= 0) return 0;
    const int s = (13 * ((t << 6) / (week_len / 60))) >> 6;
    return s > 12 ? 12 : (s < 1 ? 1 : s);
}
// ---- W-D: the presentation ladder ----------------------------------------
// Retail model ([MSS] §1.1/§1.4): >= 800x600 loads the Interface\800 set;
// 1024x768 = the 800 canvas at 1:1 centred at (112,84) under the authored
// desk surround. The recode generalizes: the hi rung activates when the
// window fits ~97% of the 800 canvas, and the page scale SNAPS to an
// integer k while s < 1.30k (1024x768 -> 1.0 exactly like retail;
// 1600x1200/1920x1200 -> 2.0; wide fractional fills stay fractional).
inline constexpr float page_scale_snap(float s8) {
    const int k = static_cast<int>(s8);
    return (k >= 1 && s8 < k * 1.30f) ? static_cast<float>(k) : s8;
}
// (user report, 1920x1080): retail's 1024x768 is a whole COMPOSITION -
// the 800 canvas at (112,84) inside the 1024x768 desk bitmap ([MSS] §1.4,
// 0x5FC220 L131-135) - so a bigger window must fit that FRAME, not the canvas:
// fitting 800x600 to the window height (the old rule, s = 1.8 at 1080p) pushed
// the desk's top and bottom 84 px off the screen, a 150-px crop at every 16:9
// size. s >= 1: the frame scale, snapped to an integer within 3% so sizes a
// hair over an exact multiple stay pixel-exact. A window that cannot hold the
// frame shows the canvas at most 1:1 and crops the desk evenly.
inline constexpr float book_frame_scale(int fbw, int fbh) {
    const float sw = static_cast<float>(fbw) / 1024.0f;
    const float sh = static_cast<float>(fbh) / 768.0f;
    const float sf = sw < sh ? sw : sh;
    if (sf >= 1.0f) {
        const int k = static_cast<int>(sf);
        return sf < static_cast<float>(k) * 1.03f ? static_cast<float>(k) : sf;
    }
    const float s8w = static_cast<float>(fbw) / 800.0f;
    const float s8h = static_cast<float>(fbh) / 600.0f;
    const float s8 = s8w < s8h ? s8w : s8h;
    return s8 < 1.0f ? s8 : 1.0f;
}
// The frame size a page renders at in a window bigger than its retail
// composition: the book's 1024x768 desk frame, the menu's 800x600 canvas. (0,0)
// = window-sized: the street view (1:1 world pixels) and any window that does
// not exceed the composition, so 1024x768 and 640x480 are untouched.
inline std::pair<int, int> book_logical_size(int win_w, int win_h, bool menu,
                                             bool book) {
    const int fw = menu ? 800 : 1024, fh = menu ? 600 : 768;
    if ((!menu && !book) || win_w < 1024 || win_h < 768) return {0, 0};
    if (win_w == 1024 && win_h == 768) return {0, 0};
    return {fw, fh};
}
inline constexpr bool hi_rung_active(int fbw, int fbh) {
    const float s8 = fbw / 800.0f < fbh / 600.0f ? fbw / 800.0f
                                                 : fbh / 600.0f;
    return s8 >= 0.97f;
}

// ---- W-D: the dual-berth table (640-space / 800-space) -------------------
// The 800 page set is RE-AUTHORED, not scaled — most berths sit within
// 1-3 px of the 1.25x design ratio (the PageSpace default map), but a
// bounded set of structural elements moved. Each B pair below is read
// straight from the dual-column record dumps
// (*_layout.txt; .data tables 0x7A5AC0/0x7AA7B0 etc.).
// PageSpace::BX/BY resolve per the active rung.
struct B {
    short x6, y6, x8, y8;
};

// Common chrome.
inline B kBSpine{257, 285, 323, 355};          // LL fr99/100
inline B kBBmBase{256, 287, 326, 409};         // SP_Res fr0
inline B kBBmItem[3] = {{263, 337, 328, 419},  // t7 offsets
                                  {264, 370, 328, 460},
                                  {264, 402, 328, 501}};
inline B kBCurlTop{598, 0, 748, 0};            // LR fr121
inline B kBCurlBot{599, 427, 747, 555};        // LR fr123
// The spread + tab strips (recs t+5060+0/+16, t+5064+0; t4 offsets).
inline B kBSpreadL{45, 39, 55, 48};            // LL1 fr0
inline B kBSpreadR{323, 40, 409, 48};          // LR1 fr0
inline B kBTabL{42, 0, 51, 0};
inline B kBTabR{327, 0, 408, 0};
inline short kTabOffX6[4] = {0, 68, 136, 204};
inline short kTabOffX8[4] = {0, 86, 171, 255};
inline constexpr short kTabOffY6 = 2, kTabOffY8 = 0;
// Roster strip (t0: authored 800 y-table, non-uniform pitch).
inline B kBRosterBase{11, 41, 11, 48};         // LL fr30
inline short kRosterItemY6[8] = {47,  99,  151, 203,
                                           255, 307, 359, 411};
inline short kRosterItemY8[8] = {52,  116, 182, 247,
                                           312, 377, 442, 507};
inline short kRosterItemX6 = 16, kRosterItemX8 = 13;
inline B kBRosterBadge{17, 64, 22, 82};        // LL1 fr66/67+p
// The eight time pies (pieceN rec +1648 + 14i, 0x46FD00 L158).
inline short kRosterPieY6[8] = {64, 116, 168, 220, 272, 324, 376, 428};
inline short kRosterPieY8[8] = {82, 147, 211, 276, 341, 406, 471, 536};
// The person card family.
inline B kBCardPlate{45, 38, 56, 48};          // LL1 fr29
// Rec +32 (0x7A5AF..) photo slip and rec +28 portrait xy, read from the
// table (0x46FD00 L255-258: plate, portrait, slip); the old (53,50)/(66,63) and
// (47,46)/(58,58) ran the face over the banner, the name rows and the band.
inline B kBCardSlip{37, 58, 43, 69};           // LL1 fr1 (640 hot 0,-4)
inline B kBCardPort{47, 62, 59, 73};           // 64 / 80 px portrait
inline B kBCardDial{216, 65, 268, 82};         // LL1 fr30+s
inline B kBCardBanner{62, 46, 95, 50};         // team-name row
inline B kBCardName[3] = {{120, 63, 146, 78},  // first
                                    {120, 78, 146, 96},  // 'nick'
                                    {120, 93, 146, 114}};// last
inline B kBCardDigit[3] = {{139, 111, 173, 143},
                                     {179, 111, 223, 143},
                                     {218, 111, 272, 143}};
inline B kBCardMoneyPlate{204, 129, 252, 163}; // LL1 fr65
inline B kBCardPay{208, 132, 258, 163};
inline B kBCardDemand{208, 146, 258, 179};
inline B kBCaptivity{48, 179, 59, 214};        // LL fr28/29
// Card action buttons (5) + column toggles.
inline B kBCardBtn[5] = {{54, 132, 62, 165},
                                   {85, 132, 101, 165},
                                   {116, 132, 140, 165},
                                   {147, 132, 179, 165},
                                   {178, 132, 218, 165}};
inline B kBTogOrders{243, 44, 306, 49};        // LL fr38-40
inline B kBTogReports{268, 44, 337, 50};       // LL fr35-37
// Squad/detail plates + row grids.
inline B kBSquadPlate{38, 265, 44, 340};       // LL1 fr2
inline B kBSquadRow0{70, 282, 88, 359};        // 13px/16px pitch
inline short kSquadRowPitch6 = 13, kSquadRowPitch8 = 16;
inline B kBDetailPlate{46, 165, 56, 212};      // LL1 fr54
// The team rows (widgets 121-129, recs +1242 + 20i) and the hood's sheet
// (0x46FD00 L491-513). Button order + tips, recs +1544..+1600: Send Hood to
// Pool, Sack Hood, Kill Hood, Promote Hood, Hood's Pay (the 800 order differs).
inline B kBTeamRow0{71, 282, 88, 359};
inline constexpr int kTeamRows = 9, kTeamRowW6 = 164, kTeamRowH6 = 16;
inline constexpr int kTeamRowW8 = 206, kTeamRowH8 = 21;
inline B kBHoodPort{47, 167, 59, 214};         // rec +1428
inline B kBHoodSlip{37, 163, 43, 210};         // rec +1432, LL1 fr1
inline B kBHoodName[3] = {{120, 175, 146, 225},
                          {120, 190, 146, 242},
                          {120, 205, 146, 261}};
inline B kBHoodMoney{205, 241, 252, 309};      // LL1 fr65
inline B kBHoodPay{209, 244, 258, 309};
inline B kBHoodDemand{209, 258, 258, 325};
inline B kBHoodBtn[5] = {{147, 244, 62, 311},
                         {54, 244, 101, 311},
                         {85, 244, 140, 311},
                         {116, 244, 179, 311},
                         {178, 244, 218, 311}};
inline constexpr int kHoodBtnFr[5] = {22, 6, 9, 25, 18};
inline B kBWatermark{49, 412, 58, 525};        // LL fr21
// Orders block (gang page, book open).
inline B kBOrdBackdrop{45, 218, 48, 272};      // ClipB fr244
inline B kBOrdListPlate{173, 218, 208, 272};   // ClipB fr254
inline B kBOrdTray{285, 326, 355, 495};        // ClipB fr247 strip
// The job card 0x4735E0 (table +5092, 0x7A7F58 / 0x7ACC48), page 3 /
// 7 / 8: the card, its four text lines, then the back sheet last.
inline B kBJobCard{44, 163, 55, 206};          // OrderScreen1 fr3
inline B kBJobSheet{38, 151, 47, 193};         // OrderScreen1 fr2
// The card's OrderScreen furniture (0x4735E0; table 0x7A7F58 / 0x7ACC48,
// tooltip row = record id - 1). piece3 triplets: normal / lit / disabled.
inline B kBJcCancel{223, 163, 277, 208};    // +12  row 311, fr 0/5/10
inline B kBJcPrio{81, 233, 104, 294};       // +26  Priority Order, fr 1/6/11
inline B kBJcSpec{44, 232, 58, 291};        // +40  Public/Private, fr 2/7/12
                                            // +68  Repeat order, fr 93/94/95
inline B kBJcWait{153, 233, 193, 294};      // +54  Wait, fr 3/8/13
inline B kBJcConfirm{222, 231, 277, 291};   // +82  Confirm Order, fr 4/9/14
inline B kBJcMen{116, 231, 146, 291};       // +96  Manpower, pieceN fr 103+n
inline B kBJcPrev{225, 188, 280, 224};      // +110 Previous Job Card, 47/49/51
inline B kBJcNext{225, 210, 280, 268};      // +124 Next Job Card, 48/50/52
inline B kBJcEdit{186, 233, 237, 294};      // +152 Edit Order, fr 56/57/58
// The card's four text rows (+166 .. +226; w 178 / 204, colour 87): raw records,
// BookPaint::textB applies the 640 lift of 0x6298E0. The 800 record is not the
// 640 one scaled (58 * 1.25 = 72.5): at 77 the clip clears the first glyph.
inline constexpr B kBJobLine[4] = {{58, 179, 77, 225},
                        {58, 193, 77, 242},
                        {58, 207, 77, 259},
                        {58, 221, 77, 276}};
inline constexpr int kJcTextW6 = 178;
inline short kOrdTrayItemX6 = 285, kOrdTrayItemX8 = 357;
inline short kOrdTrayItemY6[2] = {330, 404};   // recode faces
inline short kOrdTrayItemY8[2] = {504, 549};   // 800 t8 {9,54}
// Category column (729-732) + verb strip (743+): item berths = base +
// the t2/t3 offset tables (640 offsets live in verb_picker.h already).
inline B kBCatCol{243, 44, 307, 51};           // LL fr83 strip
inline short kCatItemY8[4] = {102, 145, 188, 231};
inline short kCatItemX8 = 20;
// The REPORTS column (ids 719-724, widget-118 state): LL fr82 base at
// the same berth, SIX item slots on the t2 offset table, lit faces
// fr41+i (the authored tab icons: order sheets / sheet pair / gravestone
// / rival / jail bars / recruits — identities pinned by the art +
// Tooltips.dat rows 146-151 this wave; the doc row "147+i" was one off).
inline constexpr int kRepTabs = 6;
inline short kRepItemY6[6] = {82, 117, 151, 185, 219, 253};
inline short kRepItemY8[6] = {102, 145, 188, 231, 274, 317};
inline constexpr unsigned kRepBaseFr = 82, kRepLitFr = 41;
inline constexpr int kRepTipBase = 146;   // Tooltips.dat caption row base
inline B kBVerbStrip{324, 43, 410, 51};        // LR plates
inline short kVerbItemX6 = 26, kVerbItemX8 = 27;
inline short kVerbItemY06 = 6, kVerbItemY08 = 9;
inline short kVerbPitch6 = 34, kVerbPitch8 = 43;
// Graphs spread.
inline B kBGraphPlate{47, 39, 54, 47};         // GraphScr1 fr0
inline B kBGraphIcon0{129, 385, 159, 481};     // +35/+44 pitch
inline short kGraphIconPitch6 = 35, kGraphIconPitch8 = 44;
inline B kBGraphView0{378, 385, 472, 481};     // view group
// Hire/personnel rows.
inline B kBHireRow0{387, 49, 480, 59};         // LR1 fr4
inline short kHireRowPitch6 = 69, kHireRowPitch8 = 86;
inline B kBHirePortrait{382, 39, 479, 51};     // LL1 fr55
// Save & Load.
inline B kBSavePlate{44, 39, 55, 48};          // SaveLoad1 fr0
inline B kBSaveTag{501, 43, 655, 61};          // fr16-18
inline B kBLoadTag{501, 222, 655, 287};        // fr19-21
// The slot rows are the records @444+20i (names, ids 109-120,
// 145x16 / 145x21) and @684+20i (dates, 60 wide) — pitch 22 / 26, read
// from the 0x7AA388 / 0x7AF078 tables (the old 23 / 29 pitch was off).
inline B kBSaveSlot0{139, 90, 187, 129};       // name rows
inline short kSaveSlotPitch6 = 22, kSaveSlotPitch8 = 26;
inline B kBSaveDate0{277, 90, 346, 129};       // date rows
inline short kSaveSlotW = 145, kSaveDateW = 60;
inline short kSaveSlotH6 = 16, kSaveSlotH8 = 21;
// (tables 0x7AA388 / 0x7AF078, SaveAndLoad.spr):
// the Game Options view's records. piece3 records carry normal / lit /
// alt frames (alt = the greyed state-2 face).
inline B kBOptSlotBg{75, 49, 112, 74};         // @310 fr26
inline B kBOptAccept{345, 210, 432, 257};      // @62 103 fr28/30
inline B kBOptReject{405, 210, 492, 257};      // @76 104 fr29/31
inline B kBOptQuitBtn{54, 403, 62, 513};       // @132 105 fr42/43
inline B kBOptVolBtn{221, 403, 309, 513};      // @146 124 fr40/41
inline B kBOptCdBtn{389, 403, 555, 513};       // @160 127 fr57/58/59
inline B kBOptObjBtn{88, 76, 105, 96};         // @286 140 fr64/65/66
inline B kBOptQuitBg{121, 76, 136, 105};       // @400 fr32
inline B kBOptRestart{141, 96, 160, 127};      // @90 108 fr34/35
inline B kBOptNewCity{141, 175, 160, 230};     // @104 107 fr36/37
inline B kBOptQuitGame{141, 258, 160, 334};    // @118 106 fr38/39
inline B kBOptVolBg{121, 76, 121, 76};         // @406 fr33
inline B kBOptSfxKnob{129, 86, 131, 104};      // @412 133 fr44
inline B kBOptCdKnob{158, 86, 164, 99};        // @418 134 fr45
inline short kOptKnobTravel6 = 215, kOptKnobTravel8 = 243;  // @302
inline B kBOptMuteSfx{125, 333, 125, 393};     // @244 125 fr60/62
inline B kBOptMuteCd{165, 333, 176, 393};      // @258 126 fr61/63
inline B kBOptTest{126, 373, 129, 446};        // @272 139 fr67/68
inline B kBOptCdBg{89, 164, 152, 172};         // @424 fr46
inline B kBOptRandom{133, 275, 188, 311};      // @174 128 fr47/48
inline B kBOptCont{205, 275, 281, 311};        // @188 129 fr49/50
inline B kBOptRepeat{278, 275, 376, 311};      // @202 130 fr51/52
inline B kBOptGameAmb{124, 169, 197, 176};     // @216 131 fr53/54
inline B kBOptIfaceAmb{255, 169, 349, 176};    // @230 132 fr55/56
inline B kBOptTrack0{105, 211, 175, 224};      // @944+20i 135-138
inline short kOptTrackPitch6 = 13, kOptTrackPitch8 = 21;
inline short kOptTrackW6 = 217, kOptTrackH6 = 16;
inline short kOptTrackW8 = 256, kOptTrackH8 = 21;
inline B kBOptObjWin{120, 140, 200, 200};      // @436 350x300
inline short kOptObjWinW = 350, kOptObjWinH = 300;
// The map child rects (records +5072 0x7A7B00 / 0x7AC7F0 right page,
// +5076 0x7A7AB0 / 0x7AC7A0 the City Maps spread) and the strips beside them
// (0x472AD0 / 0x472B90: t1 item table, 29-px pitch at 640, 36-px at 800).
struct BMapRect {
    short x6, y6, w6, h6, x8, y8, w8, h8;
};
inline BMapRect kBMapRight{325, 40, 273, 419, 410, 51, 335, 523};
inline BMapRect kBMapSpread{44, 40, 553, 419, 56, 51, 689, 523};
inline B kBMapEdge{578, 40, 718, 48};          // LL fr62
inline B kBMapZoomStrip{598, 39, 746, 52};     // Map fr0, ids 779-781
inline B kBMapFilterStrip{598, 137, 747, 175};  // Map fr7, ids 782-791
inline short kMapStripX6[10] = {3, 3, 3, 3, 3, 3, 3, 3, 3, 3};
inline short kMapStripX8[10] = {4, 4, 4, 3, 3, 3, 3, 3, 3, 3};
inline short kMapStripY8[10] = {10,  46,  82,  118, 154,
                                190, 226, 262, 298, 334};
// MoneyClip (defaults land within 2 px — pairs kept for the record).
inline B kBMoneyPlate{342, 344, 428, 430};     // LL fr97
inline B kBMoneyBills{357, 361, 445, 451};     // LwR1 fr0 paint pos (B23: rec 0x7ABD52 + hot)
inline B kBMoneyTally{365, 404, 456, 506};     // digits box 1
inline B kBMoneyCash{365, 432, 457, 540};      // digits box 2
inline B kBMoneyBtnL{342, 403, 428, 504};      // LL fr31/32
inline B kBMoneyBtnR{450, 403, 565, 504};      // LL fr33/34

}  // namespace goc::game::ui
