// The frame driver's fixed sim step and its post-step
// feeds, moved out of run()'s PLAYING branch verbatim — the one owner-side
// advance, the weekly rollover chain, the authentic sound-event
// feed and the telegram feed. The frame driver calls them in this order
// each street / book frame, between the click routing and the timers.
#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <utility>

namespace goc::core {
}
namespace goc::present {
class Camera;
struct Framebuffer;
}  // namespace goc::present

namespace goc::game {

struct AppContext;
struct SoundDirector;

namespace ui {
class MsgReader;
class UiCues;
struct WeekEnd;
namespace book {
struct BookState;
}
}  // namespace ui

class SessionTick {
public:
    SessionTick(const AppContext& app, SoundDirector& snd,
                ui::book::BookState& clip,
                ui::MsgReader& msg_reader, ui::UiCues& ui_cues,
                ui::WeekEnd& week_end, const std::string& scene_name,
                bool auto_present_news, std::function<void()> hof_score_write,
                std::function<void()> clip_rebuild_roster)
        : app_(app), snd_(snd), clip_(clip),
          msg_reader_(msg_reader), ui_cues_(ui_cues), week_end_(week_end),
          scene_name_(scene_name), auto_present_news_(auto_present_news),
          hof_score_write_(std::move(hof_score_write)),
          clip_rebuild_roster_(std::move(clip_rebuild_roster)) {}

    // The weekly rotating autosave failed SILENTLY when the saves
    // dir went unwritable mid-session. Streak latch: the invalid cue fires
    // on the FIRST failed rollover only (every failed week still logs, any
    // success resets the latch).
    bool autosave_fail_streak = false;
    // The session-scoped case trackers (primed by the session-UI reset):
    int prev_cases = 0;          // the case chime: open cases last frame
    int ui_prev_cases = -1;      // "Police open a case": -1 = unprimed

    // The one owner-side sim step: advance the World by `dt`
    // (its fixed-step scheduler), timing it into `perf_sim`. Returns the
    // week before the step.
    std::uint32_t step(double dt, double& perf_sim);
    // The rollover chain when the step crossed a week (stop-all,
    // the W19-3 HoF re-score, the digest, the W19-5 ledger bank, the
    // weekly autosave), the Weekly report + the interstitial / paper, the
    // autosave-failure cue. `cam` / `zoom` = the street view the
    // autosave records.
    void rollover(std::uint32_t week_before, const present::Camera& cam,
                  float zoom);
    // The authentic sound events (Part A/C): the case
    // chime + the SoundEventService observer at the street camera.
    void sound_feed(const present::Camera& cam, const present::Framebuffer& fb,
                    double dt);
    // The telegram feed (Message_Enqueue 0x481C20 consumers).
    void telegram_feed(std::uint32_t week_before);

private:
    const AppContext& app_;
    SoundDirector& snd_;
    ui::book::BookState& clip_;
    ui::MsgReader& msg_reader_;
    ui::UiCues& ui_cues_;
    ui::WeekEnd& week_end_;
    const std::string& scene_name_;
    const bool auto_present_news_;
    std::function<void()> hof_score_write_;
    std::function<void()> clip_rebuild_roster_;
};

}  // namespace goc::game
