// Neutral entity model for the simulation. Mirrors the original's placed objects
// (buildings from section 5, mobile units/vehicles from section 15) but flattened to
// what the P2 skeleton needs: kind, owning gang, fine-grid position, and a type index
// (economics kind for buildings, unit-type for people/vehicles). Behaviour/AI is P4.
#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace goc::core {

// 9d: the per-vehicle animated part slots kept (stock types
// carry at most a handful; vehicle_aux.h clamps the type count here).
inline constexpr std::size_t kAuxParts = 8;

enum class EntityKind : std::uint8_t {
    Building,   // section-5 tag 24 (0x8C building anchor)
    Person,     // section-15 person tags (civilian/police/hood/gangster)
    Vehicle,    // section-15 vehicle tags
    Prop,       // street furniture / misc
    Unknown,
};

struct Entity {
    std::uint32_t id = 0;         // global id (dword_79D000 space) or 0 if none
    EntityKind kind = EntityKind::Unknown;
    std::uint8_t raw_tag = 0;     // original section tag (for round-trip / debugging)
    std::uint8_t source_section = 0;  // container section the record came from (5/15)
    int gang = -1;                // owning gang 0..N-1, or -1 (neutral/civilian)
    std::uint16_t fine_col = 0;
    std::uint16_t fine_row = 0;
    std::uint16_t type_index = 0; // economics kind (buildings) / unit subtype (people)
    // Person sprite state: appearance row (PLACE13
    // w0 -> +0xC), facing (+0x0E), frame (+0x0F), anim row id (+89).
    std::int8_t sub_x = 0;        // signed sub-cell offset, world px (PLACE13 +8)
    std::int8_t sub_y = 0;
    std::uint16_t sprite_row = 0; // person: appearance row; vehicle: furniture type rec
    std::uint8_t facing = 0;
    std::uint8_t frame = 0;
    std::uint8_t detail = 0;      // furniture detail index (+0x11; vehicles)
    std::uint8_t anim_id = 0;     // row into the 101-entry anim bank
    // flags96 bit 7 as placed (the PCORE stream bit, or the
    // 0x610F50 roll on a spawned car). TrafficSystem::bind takes it; the live
    // value is TrafficSystem::Car::stop_bit.
    bool pcore_suppressed = false;
    std::uint8_t anim_set = 0;    // Actions.xtx row (+88; 0 = standard)
    std::uint8_t action = 2;      // Actions.xtx column (+17; 2 = stand)
    // HOODREC skills (+0xAC array; gang persons): extortion/combat inputs.
    std::uint8_t stealth = 128;
    std::uint8_t intimidation = 128;
    std::uint8_t firearms = 128;
    // The Business (+0xAF, skill slot 3) and Organisation (+0xB5,
    // slot 9) bytes — the pair 0x627A20 prices the legal runner with
    // (20*(org+bus)/126+80), 0x6ED5C0 the front-hosted premises
    // (50*(org+bus)/126+80) and 0x4F6220 / 0x4F5AE0 bar the FBI with.
    // Section-15 HOODREC walks and the CharGen / Hoods.xtx hire rolls carry
    // them (0xAF = Business, +0xB5 = Organisation).
    // GOCS v34 tail (a).
    std::uint8_t business = 128;
    std::uint8_t organisation = 128;
    // The five HOODREC skill bytes the named channels
    // above do not carry — +0xAC Arson, +0xAD Fists, +0xAE Driving, +0xB1
    // Explosives, +0xB4 Knives (in that order). The 0x460A20 quote reads all
    // ten (hood_skills()). Section-15 HOODREC walks, the CharGen / Hoods.xtx
    // hire rolls. GOCS v38 tail (b), sparse.
    std::array<std::uint8_t, 5> skills_aux{128, 128, 128, 128, 128};
    // The ten skills in HOODREC order +0xAC..+0xB5 (0 Arson, 1 Fists, 2
    // Driving, 3 Business, 4 Stealth, 5 Explosives, 6 Intimidation, 7
    // Firearms, 8 Knives, 9 Organisation).
    std::array<std::uint8_t, 10> hood_skills() const {
        return {skills_aux[0], skills_aux[1], skills_aux[2], business, stealth,
                skills_aux[3], intimidation, firearms, skills_aux[4], organisation};
    }
    // Law-enforcement stat quartet (+0x70..+0x73; tags 17-20 — the
    // section-15 tag-17/19 walk bytes):
    // [0] melee (>>5 CC defence) / interrogation (>>3), [1] firearm skill,
    // [2] ranged dodge (fire-formula defender class for tags 17/19),
    // [3] weapon id (1 rifle / 2 shotgun / 9 pistol in the stock scenes).
    // All-zero on non-police persons.
    std::array<std::uint8_t, 4> police_stats{};
    // Weekly wage $ (person word +0x7E), authored or hired; the weekly payroll
    // charges it. Section-15 records without an AO2 body carry 0.
    std::uint16_t wage = 0;
    // Carried money $ (person till +0x134): collections/runner profits bank
    // here and reach the gang treasury when the person returns to base.
    std::int32_t till = 0;
    // The crew head's illegal team box (person +0x180).
    // The order-result reports move a Collect / Extort member's till here
    // (0x4CDDA0 / 0x4D0F90 on the member's head +0xC0; the head's own till
    // via 0x49B0F0 / 0x49AE90), as does the kind 7/18/21 OrderTarget
    // handback 0x495770; the head's weekly remit 0x48E140 L279-289 banks
    // it into the illegal lane +0x4F4 (minus the underpaid-greed cut) and
    // zeroes it. Nonzero across a rollover only for an arrested / dead
    // head (the remit gate). GOCS v51 tail, sparse.
    std::int32_t team_box = 0;
    // 9d (core/move/vehicle_aux.h): a road vehicle's animated
    // part state - count +0x18 (0xFF = not yet initialised from the type
    // record), phase bytes *(+0x1C), direction bytes *(+0x20).
    std::uint8_t aux_n = 0xFF;
    std::array<std::int8_t, 8> aux_phase{};
    std::array<std::int8_t, 8> aux_dir{};
    std::uint8_t aux_cursor = 0;   // +0x24: the next door 0x615410 tries
    // Lifetime pocketed skim $ (person +0x13C): an underpaid member's cut of
    // the remit (0x48E140/0x4C3AA0 greed rule) writes THIS WEEK'S pocketed
    // skim here — money that LEAVES the gang economy. Week-scoped, not a
    // lifetime sum: retail's remit prolog zeroes the +0x13C box every weekly
    // call (addendum). Stat only (no gameplay
    // consumer in the original); serialized in GOCS v14 (the
    // rider — retail carries the field in its save entity record).
    std::int32_t skim_kept = 0;
    // The accountant's 16-week evasion ring (person +0xB0 i32[16] + the
    // +0xF0 slot byte, accountant class): the accountant
    // weekly 0x4BEF30 advances slot = (slot+1)&15 and zeroes it ahead of
    // the levy, the levy skim 0x4BF180 writes the week's saved cut there.
    // 0x4BF160 counts the positive slots (the FBI's "evasion weeks"),
    // 0x4BF140 tests for any. Zero on every non-accountant; serialized
    // sparsely (GOCS v29 tail b).
    std::array<std::int32_t, 16> evasion_ring{};
    std::uint8_t evasion_slot = 0;
    // Identity gender (A-01; the original's person identity bit0
    // bark gender = `entity flags & 1`, OnPersonDied `person+0x28 & 1`):
    // 0 = unauthored (voice consumers derive a deterministic stand-in, see
    // game/sound_events person_female), 1 = male, 2 = female. Additive;
    // loaders/citygen/editor can author it when the section-15 identity
    // word parse lands. Not serialized (0 default reproduces on load).
    std::uint8_t gender = 0;
    // The person +0x24 face word written by the 0x666CC0
    // appearance pick (bits 0-5 HEAD id, 6-7 hair, 8-10 eyes, 11 nose, 12-14
    // mouth; core/entity/appearance.h). 0 = never rolled. GOCS v38 tail (d).
    std::uint32_t face_bits = 0;
    // The person-stream bytes (GOCS v37 tail, sparse):
    // +0xC4 carried weapon (0 unarmed; 1 rifle / 2 shotgun / 3 tommy
    // / 9 pistol / 10 twin pistols; writers Hood_SetWeapon 0x6F9970 via the
    // AI dispatch 0x6DBFE0, the hire 0x6D8D10 / death 0x6F84B0 /
    // return-to-base 0x4E0AB0 / 0x6F9950 zeroings). +0x9A wage
    // demanded (0x460A20 hire quote, 0x460300 weekly ratchet). +0x80
    // Intelligence (0x460640 roll, Hoods.xtx rec+0x01). The name
    // identity +0x28 bits 1-4 ethnic / +0x3C first / +0x3D surname index.
    // +0x3E/+0x3F the home cell (fine col/row) 0x4C3AA0 banks on.
    std::uint8_t weapon = 0;
    // A crew head's (tag 28/31) armory, the dwords
    // +0x184 twin pistols / +0x188 pistol / +0x18C shotgun / +0x190 rifle /
    // +0x194 tommy / +0x198 the non-gun type 5. Filled from the gang stock
    // by Give Weapon 0x683270 (Take 0x683530 the inverse); 0x494410 arms
    // the human gang's men from it; Person_DropWeapon 0x6F8D70 consumes it
    // ahead of the gang stock. Zero on everyone else. GOCS v38 tail.
    std::array<std::int32_t, 6> lt_armory{};
    // UI-TEAMNAME (U8.4): a team record's (tag 28) name, retail +352 (+0x160).
    // Promotion writes "<forename>'s Team" (0x499F80; "' Team" after a final 's'),
    // scenarios author it (the section-15 tag-31 +352 blob), the gang card edits it
    // (0x687170 / 0x687030, at most 50 chars). Empty = none (the card shows "No name").
    // GOCS v70.
    std::string team_name;
    std::uint16_t wage_demand = 0;
    std::uint8_t intelligence = 128;
    std::uint8_t ethnic = 0;
    std::uint8_t first_name = 0;
    std::uint8_t second_name = 0;
    // T1: +0x70 the nickname index, nicks[+0x70] (vt+0x78 0x461AF0 on the
    // person classes; the AO2 stream's byte 1, 0x44A350; a hire's Hoods.xtx nick). GOCS v75.
    // kNoNick (past the 216-name pool) = none: a non-AO2 class, a generated hire.
    static constexpr std::uint8_t kNoNick = 0xFF;
    std::uint8_t nick_name = kNoNick;
    // G2B (W5.4 (a), GOCS v88): a gang command's own name strings, +2036 / +2064 / +2050
    // (forename / nickname / surname), which his vt+0x70 / vt+0x12C / vt+0x74 (0x6DE960 /
    // 0x6DE980 / 0x6DE970) return. 0x6CBE10 copies them from the New Game blob for a named
    // slot (the human's), with +0x3C = +0x3D = +0x70 = 0; an unnamed slot's are the getters
    // of his rolled bytes, so the recode leaves them empty and reads the bytes. Set: the
    // name surfaces (person_name_parts) read them first.
    std::string name_first, name_nick, name_last;
    std::uint8_t home_col = 0;
    std::uint8_t home_row = 0;
    bool has_home = false;        // home authored (M-family person records)
    // 1 + the week he joined a gang (hire / Recruit; 0 = authored
    // or never; the paper after that week's rollover sees week_ == it) — the LUCKY'S IN TOWN! reduction's stand-in for the +0x27C
    // recruit-pool membership. GOCS v37 tail.
    std::uint32_t joined_week = 0;
    // +0x9D, weeks of service, the live byte. A
    // scenario person starts on his authored byte; the hire register 0x6D8D10 sets 100
    // (L33, @0x6D8D8B) on every hire path; the person ctors 0x460120 / 0x460640 zero
    // it, so a runtime-minted man starts at 0. 0x460300 L97-L99 (@0x4603FC..0x460408) adds
    // one, cap 255, for every person whose weekly reaches it (World::run_weekly_crew_morale):
    // a posted class-28 / 31 man (0x4C3AA0 L45, 0x48E140 L1263) and the command person
    // stand still. The prisoner record 0x4A6C60 reads it (>> 3 men, >> 4 buildings).
    // GOCS v59 tail; the live byte from v69 (before v69 the field held the authored or
    // hire byte and legacy_age() derived the rest).
    std::uint8_t age_base = 0;
    int age_weeks(std::uint32_t week) const {
        (void)week;   // R10: the byte is kept live; the week no longer adds to it
        return age_base;
    }
    // The pre-v69 derivation (every rollover counted from the authored byte, or from the
    // hire week), which the pre-v69 load turns into the live byte.
    int legacy_age(std::uint32_t week) const {
        const std::uint32_t served =
            joined_week == 0 ? week : (week + 1 > joined_week ? week + 1 - joined_week : 0);
        return static_cast<int>(served + age_base > 255 ? 255 : served + age_base);
    }
    // The authored +0x7E as loaded. It keeps the underpaid gate honest
    // for a member whose live wage was cut to 0 (paid_wage()).
    std::uint16_t baked_wage = 0;
    int paid_wage() const { return wage > 0 ? wage : baked_wage; }
    // 0x4C3AA0 `+0x7E < +0x9A` — paid below his demand.
    bool underpaid() const { return paid_wage() < wage_demand; }
    // Person-identity knownness (the retail person +0x84
    // bits 8-11, setter Person_SetIdentityKnownToGang 0x4615A0): bit g =
    // gang g knows WHO this person is (name/face/gang mark). Writers:
    // reveal-on-occupier (a building reveal marks its tag-28/30 occupier,
    // the W1/W2/W3 rider), the W4 interrogation roster dump, the racket
    // passer-spot 1-in-7 (0x5A3E4D), the info-purchase family (staged —
    // no lawyer page yet). Serialized sparsely in the GOCS v20 tail.
    std::uint8_t identity_known_mask = 0;
    // The tester (Person_IsIdentityKnownToGang 0x461600 — the 0x503A90
    // undercover/name-gate filter): a gang always knows its OWN members;
    // civilians/law carry no bits (their consumers gate on tag classes).
    bool identity_known_to(int g) const {
        return g >= 0 && g < 4 &&
               (g == gang ||
                (identity_known_mask & (1u << static_cast<unsigned>(g))) != 0);
    }
    // Life state (death via the combat resolver: wound class 3/4).
    bool alive = true;
    // Justice state (§5.6): heat
    // accumulates from crime filings (person +0x7C i16); wanted = flags84
    // bit6 (squeals/court/FBI thresholds); arrested = bit7 (escorted to
    // custody). loyalty (+0x9C) gates squeals and the informant test.
    std::int16_t suspicion = 0;
    std::uint8_t loyalty = 128;
    bool wanted = false;
    bool arrested = false;
    // Delivered to the station (prisoners bank): off the map until the
    // weekly prisoner pass releases them — or for ever once convicted.
    bool custody = false;
    // Guilty verdict latch: a conviction is permanent —
    // the convict leaves the gang at the verdict and is world-removed when
    // the court case closes. There is NO sentence countdown in the
    // original; jail_weeks stays as the save-compat / bail-UI field.
    bool convicted = false;
    std::uint8_t jail_weeks = 0;
    // The person's +0xA0 low byte: bits 0-4 = the
    // cop-killer counter (+2 per police/FBI murder filing on the perp and
    // his team, wrapping; -1 when the police docket deletes the murder;
    // count > 10 makes the FBI flag arrest-on-sight, person flag 0x20),
    // bits 5-7 = the 0x460300 week sub-counter (every 8th week the count
    // steps down by one). Readers mask with 0x1F.
    std::uint8_t cop_kills = 0;
    bool arrest_on_sight = false;
    // Officials' per-gang hostility ("favor", the marker15 channel): read
    // by the verdict roll on judges and jurors; bribes lower it, docket
    // pressure raises it. 0 = neutral/bought.
    std::array<std::uint8_t, 4> official_favor{};
    // The person attitude pair +0x18 hostility[4] / +0x1C fear[4]
    // (0x5A2AB0 / 0x5A42B0 getters, vt+0x6C / 0x5A42E0 writers; the 0x5A4400
    // resistance (h - f + 256) >> 1). Seeded from the stream's M base
    // (stream +14 / +18) for every scenario person, and from the 0x5D1FB0
    // hire roll for hires; persons minted outside both (weekly civic /
    // civilian top-ups) keep the neutral 128 stand-in. Writers: the police
    // payroll (0x75D3B0 / 0x75DA90, core/police/payroll.h); readers: the
    // 0x7496F0 sighting gate and the 0x5A4400 resistance users. GOCS v34
    // tail (c), sparse.
    std::array<std::uint8_t, 4> attitude_hostility{128, 128, 128, 128};
    std::array<std::uint8_t, 4> attitude_fear{128, 128, 128, 128};
    // The third per-gang channel +0x20 (0x5A4380 getter; stream
    // +22..25) - the intimidate resist arm files the crime only when it runs
    // over 200 toward the gang (0x4DE2FE). The M ctor 0x5A1580 zeroes it.
    // GOCS v35 tail, sparse.
    std::array<std::uint8_t, 4> attitude_crime{0, 0, 0, 0};
    // S36: a class-24 record's +0x70/+0x72 cell (Pos6; the section-5 L1 load
    // 0x468BE0 -> 0x6062F0), the centre of the weekly 0x4692D0 opinion spread.
    // -1 / -1 when not authored (the Pos6 ctor 0x606340's default). GOCS v76
    // tail, sparse (retail's class-24 save 0x468C30 writes it).
    std::int16_t anchor_col = -1;
    std::int16_t anchor_row = -1;
    // Police +0x90 bits 0-3 = flag A — on gang g's payroll (0x51B2C0
    // get / 0x51B320 set / 0x51B390 clear). GOCS v34 tail (c).
    std::uint8_t payroll_flags = 0;
    // The D.A. bribe's marks, gang index + 1 (0 none). A witness's is
    // the 3-bit field at person +100 bits 13-15 (setter 0x5DDCD0, test 0x5DDC60), a
    // juror's the one at +0x24 bits 24-26 (setter 0x5A4870, test 0x5A47E0). The only
    // writer is 0x75F940 case 0x16; the readers are the Clipboard's lists 28 / 25
    // (0x501970, 0x500B50), its mode-3 row mark (0x50E000) and the map's person
    // click gate (0x70C6D0). Nothing clears them. GOCS v58.
    std::uint8_t case_witness_mark = 0;
    std::uint8_t case_juror_mark = 0;
    // S40 (.1): the person +0x24 bits 20..23, bit g = "he tipped the police
    // off about gang g" (reader 0x5A4720, setter 0x5A4780; no writer clears them, only
    // the record ctors). Every setter call follows a victim's refusal whose +0x20
    // channel toward g runs over 200, after the crime it files (vt+0x144 / 0x40183E,
    // +0x24 += 5, 0x43AED0): 0x4DD6A0 (Bribe), 0x4DE030 (Intimidate), 0x4DFCB0,
    // 0x75E0E0 and 0x75F940 mark the victim person; 0x4CD730 / 0x4DD9C0 / 0x4C64C0
    // and Intimidate's keeper arm the occupier (Cell::occ_tip_marks). Readers: the
    // Bribe page plane +0x2AC (0x5AB500, the strip's +0x37C cover), the Clipboard's
    // person lists (0x500B50 / 0x500F00 / 0x501970 / 0x502C40) and the map's tag-16
    // click gate (0x70C6D0 L26). GOCS v79.
    std::uint8_t tip_marks = 0;
    // The gang a walk-out left (0x460300 L201-206 logs him to the event
    // book's type 1), which the Deaths report shows as "(DESERTED)". -1 none. GOCS v58.
    std::int8_t deserted_gang = -1;
    // Two person +0x84 bits. `settled` is 0x200000, "has
    // had a reset with this employer": the weekly reset sets it for an employed person
    // ahead of its loyalty step (0x460300 L106), an accepted Recruit offer clears it
    // (0x4CF0A0 L350) and so does the ctor (0x460120); no hire path writes it. The
    // release 0x6D87A0 reads it (L38-L39): a settled leaver costs every list person of
    // his gang 2 loyalty (0x6D40A0). `leaving` is 0x100000: an accepted Recruit sets it
    // (0x4CF0A0 L348) and the man walks out at his next reset (0x460300 L201), which
    // clears it at its end (L209). A scenario person takes both from his authored +0x84
    // dword (0x44A350 reads it whole). GOCS v67.
    bool settled = false;
    bool leaving = false;
    // WATCH-SCATTER: person +0x84 bit 0x800000. The watch window's SetTarget
    // 0x4A91C0 (L66-L77) sets it on a rival 27..31 of an AI gang in single player; the
    // window's 0x4A8C90 and the weekly reset 0x460300 (step 1, L49) clear it. Read by
    // the ReturnToBase execs (0x4CED60 L74, 0x4BF5D0 L457, 0x75E0E0 L526): the walk's
    // target is scattered by 0x60B040(25). GOCS v81.
    bool watch_scatter = false;
    // -B: on his gang's +0x15C list. A class-31 lieutenant record held
    // (+0x84 bit 7) at his weekly 0x48E140 is re-made there as a class-29 hood (the tail's
    // held arm, @0x48F39E-@0x48F40F); each rollover 0x6CFB30 (L1063-L1110) deletes his
    // order and, once he is no longer held, moves him to the pool +0x13C and resets him; a
    // held one stays there with no reset. GOCS v84.
    bool parked = false;
    // The LAWYER's +0xCC payroll node list {fee, officer,
    // half-paid} (0x75D3B0 appends, 0x75DA90 pays weekly, 0x4F6750 culls).
    // Empty on everyone else. GOCS v34 tail (d), sparse.
    struct PayrollNode {
        std::uint32_t officer_index1 = 0;   // entity index + 1
        std::int32_t fee = 0;               // node dword[0]
        bool half_paid = false;             // node dword[2]
    };
    std::vector<PayrollNode> payroll;
    // While arrested: the escorting officer's entity index + 1 (0 = none).
    std::uint32_t escort_officer = 0;
    // RAID-RECLASS stage 3 (.3 / O4): a gang command (class 30) the raid
    // holds standing. 0x585CB0's tag-30 arm runs his vt+0x104 0x4616D0, which sets +0x84 bit
    // 0x80 (`arrested`) and his holder +0xA4 := the detail, and, for a class 30, nothing else:
    // no goal flush, no follow, no escort. held_standing marks that state (arrested with no
    // escort; custody only once moved to the station); held_by1 is +0xA4, the recode's detail
    // (the raid squad's leader, entity index + 1), which his per-tick slot 0x462F30 watches.
    bool held_standing = false;
    std::uint32_t held_by1 = 0;
    // Week-order/meeting mode (person +0x150 bits 2-3):
    // 0 Normal / 1 InWeekOrder / 2 GoingToMeeting / 3 AtMeeting.
    std::uint8_t week_order_mode = 0;
    // ROSTER-LINKS (.1 / M5a): retail keeps two roster links per man.
    // crew_leader_index1 is +0xC0, his TEAM: the class-31 0x284 lieutenant whose pool list
    // +0x1A0 he is on. The team join 0x48DE90 writes it (@0x48DEBF, with +0xBC := 0); the
    // team readers (the +0x1A0 / +0x1AC walks, the gang page) read it. Entity index + 1;
    // 0 = the gang's pool (a lieutenant's own +0xC0 names himself; the recode keeps 0).
    std::uint32_t crew_leader_index1 = 0;
    // head_index1 is +0xBC, his crew HEAD: the meeting check-in 0x5226D0 writes the host
    // (@0x522A11 / A7A / B07 / B84 / C46) and only reads +0xC0; the assembly 0x48FF60 writes
    // the squad leader (@0x491362; squad_leader1 below is the live squad); the copy into a
    // new class-28 head (0x4D9C20) and the team join clear it. Its readers are the +0x114
    // staff walks (the street look 0x4C8520 / 0x4E0950 / 0x4E0A20, the death notify 0x6F84B0
    // L279, the suspicion and team list of 0x4DB700) and the raid's vt+0x104 (0x585CB0
    // -> 0x6F8F90). Entity index + 1; 0 = none. GOCS v97.
    std::uint32_t head_index1 = 0;
    // RAID-RECLASS stage 2: a class-31 lieutenant on his gang's
    // second list +0x11C, appended at run time (0x6F8F90's +0x74 arm, 0x68BE60 @0x6F9239),
    // so not one of the gang page's +0xFC tabs. GOCS v98.
    bool second_list = false;
    // The squad of a crew order. The
    // leader's member list (+0x114 CList; entity index + 1 per member) and
    // the member's squad-leader backref (+0xBC as the 0x48FF60 assembly
    // writes it @0x491362; the assembly writes head_index1 too, and
    // squad_leader1 is the recode's live squad, cleared when the squad
    // dissolves). squad_released = the gangster
    // tick's release of the leader's wait-forever Stop (0x4C3DD0 case 1:
    // goal+8 := 1 once vt+0xD0 0x4C5F70 reports the squad gathered).
    // GOCS v40 tail (a), sparse.
    std::vector<std::uint32_t> squad;
    std::uint32_t squad_leader1 = 0;
    bool squad_released = false;
    // Life state 4 Burning — the goal-9 run of
    // 0x5DC080 / 0x5D2740 case 9 (core/combat/choreo.h). `alive` is false
    // while burning (the retail alive mask); the run ends in the body.
    // timer = goal+14, dir = goal+12/+13. GOCS v44 tail, sparse.
    bool burning = false;
    // p+0x64 bits 20-21, the outcome goal 13 left him with (0 up, 1 knees,
    // 2 down; 3 once 0x5DE580 has run). GOCS v60 tail, sparse.
    std::uint8_t beaten = 0;
    // +0xB8 bit 1. 0x4C5D70 sets it on a person and each of his men
    // when an order of his ends; Assault ph0 clears it for a leader out with his
    // men; 0x5D7110 case 0xD reads it to pick the fighting set. GOCS v61 tail, sparse.
    bool order_ended = false;
    std::uint8_t burn_timer = 0;
    std::int8_t burn_dx = 0, burn_dy = 0;
    // A Die (vt+0x30, 0x5DB940) fall in progress: goal 4's anim row, then
    // the body (action 13). 0 = none (1.4).
    bool falling = false;
    // The flee goal (type 5, 0x5DBF30): the
    // threat (entity index + 1; goal+8); 0 = not fleeing. GOCS v44 tail.
    std::uint32_t flee_from1 = 0;
    // Driver-based vehicle model (core/move/driving.{h,cpp}):
    // persons bind to a car and ride HIDDEN inside it. `aboard` mirrors the
    // original's Vehicle-goal phase 1 — Person_Update 0x460AE0 detaches the
    // rider from the cell chain ("invisible while riding", sub_712810) and
    // phase 3 setPos(vehicle->pos) restores it at the parked car. Bindings
    // are transient (rebuilt at load, like the meeting mode bits).
    std::uint32_t vehicle_index1 = 0;  // person: bound car (entity index+1)
    std::uint32_t driver_index1 = 0;   // vehicle: person at the wheel (+1)
    bool aboard = false;               // person: riding (off-map, not drawn)
    // (cmds 31-34): the vehicles held on a person's
    // own list (lieutenant +0x220 / accountant +0xAC / lawyer +0xEC), per
    // Resources row: 0 = the closed sedan (type 13, +356 == 0), 1 = the van
    // (type 12), 2 = the roadster (type 13, +356 == 1). Retail keeps vehicle
    // objects; the recode keeps the per-class count. GOCS v39 tail,
    // sparse.
    std::array<std::int32_t, 3> lt_vehicles{};
    // The el-train head's +0x54 bit 0 (the iso draw bob, +1 px;
    // RailSystem writes it each tick). Cosmetic, not serialized.
    std::uint8_t bob = 0;
    // (core/sim/street_look.cpp): the
    // street-look state. look_tick = the +0x44 tick byte the look cadence
    // gates read; retail's Mobile_init2 gives it a random phase (RNG call
    // tag 0x1B9), the recode adds the pure per-id phase street_look_phase()
    // at every read instead (so runtime-minted persons need no seeding).
    // seen_cooldown = +0x5C..+0x5F, per gang: 166 when one of gang g's men
    // slots this person (civ16 vt+0x98 0x5D24F0, reached through 0x462720
    // for the gang classes), -1 per person tick (0x5D2740 L436-449; the
    // hood Attack arm 0x6F22D0 L654-665). A tip / bark fires only at 0.
    // threat = the +0x2C..+0x38 slot dwords (entity index + 1) and
    // threat_count = +0x28 bits 5-6 (0..3, wraps — 0x6F66E0 never bounds
    // it). GOCS v43 tail, sparse.
    std::uint8_t look_tick = 0;
    std::array<std::uint8_t, 4> seen_cooldown{};
    std::array<std::uint32_t, 4> threat{};
    std::uint8_t threat_count = 0;
    // +0x98, the gangster's territory gang
    // (0x462820 every 64 ticks: the LAST g in 0..3 whose +0x54C turf
    // bitmap holds his block; unchanged when none does; 0xFF = never
    // set). The keepers' vt+0x98 record writes seen_cooldown above.
    // GOCS v47, sparse.
    std::uint8_t territory_gang = 0xFF;
    // On the city map (rendered, simulated)?
    bool on_map() const { return alive && !custody && !aboard; }

    // Patrol beat area (police sergeants; section-15 OTGT blob A — 1 bit per
    // block MSB-first). Shared so entity copies are cheap; null = no beat.
    struct PatrolArea {
        std::uint32_t w = 0, h = 0;
        std::vector<std::uint8_t> bits;
        bool has(int bc, int br) const {
            if (bits.empty() || bc < 0 || br < 0 ||
                static_cast<std::uint32_t>(bc) >= w ||
                static_cast<std::uint32_t>(br) >= h)
                return false;
            const std::size_t i = static_cast<std::size_t>(br) * w + bc;
            return (i >> 3) < bits.size() &&
                   (bits[i >> 3] & (0x80u >> (i & 7))) != 0;
        }
    };
    std::shared_ptr<PatrolArea> patrol_area;
};

class EntityStore {
public:
    void add(const Entity& e) { entities_.push_back(e); }
    void clear() { entities_.clear(); press_cohort_ = 0; press_first_ = 0; }
    std::size_t size() const { return entities_.size(); }
    // The runtime id formula's count and the hash rolls' index. The press walkers
    // aren't in either: their cohort must not renumber anyone the sim's rolls key on.
    std::size_t id_size() const { return entities_.size() - press_cohort_; }
    std::uint32_t seed_index(std::size_t i) const {
        return static_cast<std::uint32_t>(press_cohort_ != 0 && i >= press_first_ + press_cohort_
                                              ? i - press_cohort_
                                              : i);
    }
    void set_press_cohort(std::size_t first, std::size_t n) {
        press_first_ = first;
        press_cohort_ = n;
    }
    const std::vector<Entity>& all() const { return entities_; }
    std::vector<Entity>& all_mutable() { return entities_; }  // sim systems (movement)

    std::size_t count(EntityKind k) const {
        std::size_t n = 0;
        for (const Entity& e : entities_) if (e.kind == k) ++n;
        return n;
    }

private:
    std::vector<Entity> entities_;
    std::size_t press_cohort_ = 0, press_first_ = 0;
};

// The top crew head (+0xC0) of a person: the last live tag-28/31 up his
// crew-leader chain (entity index + 1; 0 = none). A head is his own head.
// (World::top_crew_head forwards here;  uses it from the
// order system for the 0x495770 handback.)
inline std::uint32_t crew_head_of(const std::vector<Entity>& all,
                                  std::uint32_t index1) {
    std::uint32_t head = 0;
    std::uint32_t cur = index1;
    for (int hop = 0; hop < 8 && cur != 0 && cur <= all.size(); ++hop) {
        const Entity& p = all[cur - 1];
        if (p.kind != EntityKind::Person || !p.alive) break;
        if (p.raw_tag == 28 || p.raw_tag == 31) head = cur;
        cur = p.crew_leader_index1;
        if (cur == index1) break;
    }
    return head;
}

// A person's own vt+0x110 (top) and vt+0x10C (mean) stat getters.
// Tags 26 / 27 (0x461B30 / 0x461B20): Intelligence / 4 both. Tags 28 / 29 / 31 (0x6F9620 /
// 0x6F95C0): top = max(I / 4, max skill), mean = (I / 4 + the ten skills) / 11. The wage
// quote 0x460A20 and the Recruit sweep's skill tests (0x4CF0A0 ph3) read them.
inline int person_stat_top(const Entity& e) {
    int top = e.intelligence >> 2;
    if (e.raw_tag == 26 || e.raw_tag == 27) return top;
    for (const std::uint8_t s : e.hood_skills())
        if (s > top) top = s;
    return top;
}
inline int person_stat_mean(const Entity& e) {
    const int i4 = e.intelligence >> 2;
    if (e.raw_tag == 26 || e.raw_tag == 27) return i4;
    int sum = i4;
    for (const std::uint8_t s : e.hood_skills()) sum += s;
    return sum / 11;
}

// 0x6D8B80 (gang_list_strength): the gang's men on its lists, the live and unconvicted
// persons with its code less the section-15 tag-28 owners, who stand on none.
inline int gang_list_strength_of(const std::vector<Entity>& all, int g) {
    int members = 0;
    for (const Entity& e : all)
        if (e.kind == EntityKind::Person && e.alive && !e.convicted && e.gang == g &&
            !(e.source_section == 15 && e.raw_tag == 28))
            ++members;
    return members;
}

// 0x6D40A0, a loyalty add to every person on gang g's lists: the two
// specialists, both lieutenant lists with each one's three lists and their crews, and the
// lists +0x13C / +0x15C / +0x1BC, each through the saturating 0x463400 (0..255). Those are
// the people the bill 0x6D3B20 walks, which the recode takes as a wage over 0 (the pay
// ladder's hits in gang_finance.cpp read the same set). The release 0x6D87A0 calls it with
// -2 for a settled leaver while he is still on his list (L38-L39).
inline void gang_lists_loyalty_add(std::vector<Entity>& all, int g, int delta) {
    for (Entity& e : all) {
        if (e.kind != EntityKind::Person || !e.alive || e.gang != g || e.wage == 0) continue;
        if (!((e.raw_tag >= 26 && e.raw_tag <= 31) || e.source_section == 0xFF)) continue;
        const int v = static_cast<int>(e.loyalty) + delta;
        e.loyalty = static_cast<std::uint8_t>(v < 0 ? 0 : v > 255 ? 255 : v);
    }
}

}  // namespace goc::core
