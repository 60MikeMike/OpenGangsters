// The newspaper's rollover story facts as a SIM-SIDE
// digest. The weekly "diff the world against the last rollover" derivation
// the app ran inline (the deaths delta + the casualty photo ids, the gang
// mayor change, the election deltas) is fed from the World at each
// rollover like the telegram feed — the web version's presentationEvents
// pattern: the sim side derives, the UI consumes. Pure: it READS the World
// (const) at a session build and at each rollover and never writes sim
// state. The app owns one feed per session (rebased with every session
// build, the reset_session_ui) and the paper reads digest().
//
// The deaths seam (wave-13 F1): the corpse
// baseline is reconstructible from serialized state alone — corpses persist
// in the entity store, every mid-week death runs through
// SimTelemetry::count_kill and the rollover-pass removals land BEFORE the
// weekly telemetry reset — so between rollovers wk_kills IS the corpse
// delta since the last rollover:
//   corpse count at the timeline's last rollover
//     = (dead persons now) - telemetry().wk_kills.
// Fresh sessions get the authored corpse count (wk_kills = 0), so week-0
// deaths reach the week-1 paper instead of a -1 sentinel swallowing them.
#pragma once

#include <cstdint>
#include <vector>

namespace goc::core {

class World;

// The week's derived story facts.
struct NewsDigest {
    // Deaths during the last completed week (the corpse-count delta).
    int deaths = 0;
    // W19-4 secondary photos (rec +0x146 grid): the entity IDS of the
    // week's NEW dead, diffed from the previous rollover's corpse set (up to
    // 8 — the retail mgmt+0x3C14 slot count; the retail WRITER of those
    // slots is un-RE'd, spec B.6#1 — this casualty roundup is the recode's
    // documented producer). A load's first paper shows the toll count
    // without photos (the pre-load week's identities are not
    // reconstructible — the documented one-week face undercount).
    std::vector<std::uint32_t> dead_faces;
    // A gang mayor took office since the previous rollover. A session build
    // or load takes the seated gang mayor into the snapshot, so
    // he is not reported as new at the first rollover after it.
    bool mayor_new = false;
    // Election deltas (the 0x59Axxx story family): the race opened
    // this week (1 term-end / 2 mayor died), the campaigners in / out masks
    // (bit g = gang g), and the day's result (1 a gang takes office / 2 the
    // incumbent is re-elected / 3 an NPC official takes City Hall) + the
    // official's entity index1 for result 3.
    int race_begun = 0;
    std::uint8_t camp_in = 0;
    std::uint8_t camp_out = 0;
    int election_result = 0;
    std::uint32_t result_person = 0;
    // The seated NPC mayor person (index1, 0 = none) as of the last rollover
    // / session build — the re-elected story names him when no gang holds
    // office.
    std::uint32_t mayor_person = 0;
};

class NewsDigestFeed {
public:
    // Dead persons currently in the store.
    static int dead_count(const World& w);
    // The deaths baseline for a just-loaded / just-built world: the corpse
    // count as it stood at the timeline's last completed rollover.
    static int dead_baseline(const World& w);
    // The corpse-ID set (the photo diff's snapshot).
    static std::vector<std::uint32_t> dead_ids(const World& w);

    // A session build / load: rebase the snapshot on the world as it stands
    // (the corpses, the gang mayor, the race and the campaigners) and clear
    // the digest. A rebase alone cannot give back a change made between the
    // last rollover and a save; GOCS v62 saves the election words for that
    // (snapshot / restore_snapshot below).
    void rebase(const World& w);
    // The weekly rollover: diff the world against the snapshot into a fresh
    // digest, then advance the snapshot.
    void rollover(const World& w);

    const NewsDigest& digest() const { return digest_; }

    // C6 (GOCS v62): the election words of the snapshot, as they stood
    // at the last rollover: the gang mayor, the race, the campaigners' mask
    // and the seated NPC mayor person. The save carries them, so a mayor who
    // took office (or a gang that entered the race) between the last rollover
    // and the save is still next week's story after a load.
    struct Snapshot {
        std::int32_t mayor = -1;
        bool race = false;
        std::uint8_t camp = 0;
        std::uint32_t mayor_person = 0;
    };
    Snapshot snapshot() const {
        return {prev_mayor_, prev_race_, prev_camp_, digest_.mayor_person};
    }
    // After the loader's rebase: the save's words replace the rebased ones.
    // They hold until the next rollover against any further rebase of the
    // same world at the same instant (the app rebases once more when it
    // resets its session UI after a load); a rebase of anything else drops
    // them.
    void restore_snapshot(const World& w, const Snapshot& s);

private:
    static std::uint64_t instant_key(const World& w);
    void apply(const Snapshot& s) {
        prev_mayor_ = s.mayor;
        prev_race_ = s.race;
        prev_camp_ = s.camp;
        digest_.mayor_person = s.mayor_person;
    }

    NewsDigest digest_;
    int prev_dead_ = -1;   // -1 = never based (a feed that was not rebased)
    std::vector<std::uint32_t> prev_dead_ids_;
    int prev_mayor_ = -1;
    bool prev_race_ = false;
    std::uint8_t prev_camp_ = 0;
    // A restored snapshot and the world instant it was restored at.
    bool restored_ = false;
    std::uint64_t restored_key_ = 0;
    Snapshot restored_snap_;
};

}  // namespace goc::core
