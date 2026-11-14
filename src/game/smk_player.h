// Smacker video playback (libsmacker): decodes CUT/*.smk cutscenes and the
// intro/credits reels into RGBA framebuffers with PCM audio pushed through
// the platform audio system. Frame pacing follows the file's usf
// (microseconds per frame); playback is skippable (any click/key).
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "present/views/iso_view.h"

struct smk_t;   // libsmacker opaque

namespace goc::game {

class SmkPlayer {
public:
    ~SmkPlayer();
    SmkPlayer() = default;
    SmkPlayer(const SmkPlayer&) = delete;
    SmkPlayer& operator=(const SmkPlayer&) = delete;

    // Open a .smk file; false when missing/corrupt (caller skips playback).
    bool open(const std::string& path);
    void close();
    bool is_open() const { return smk_ != nullptr; }

    int width() const { return w_; }
    int height() const { return h_; }
    double us_per_frame() const { return usf_; }
    bool finished() const { return finished_; }

    // Latched when libsmacker reports a render failure (corrupt
    // interior chunk in a reel whose header opened fine). A decode error is
    // END-OF-REEL: next_frame()/predecode_audio() return false, finished()
    // goes true, and the caller skips the reel with a log — the same
    // graceful degradation as missing/truncated files, never a crash.
    bool decode_error() const { return decode_error_; }

    // Decode the next frame into `out` (sized w x h) and append this frame's
    // PCM to `audio_out` (16-bit mono/stereo per `audio_channels`).
    // Returns false when the reel is done.
    bool next_frame(present::Framebuffer& out, std::vector<std::int16_t>& audio_out);

    // Pass-1 audio extraction WITHOUT the video decode: walks the whole reel
    // with video disabled (libsmacker skips the palette + video plane work),
    // appending track-0 PCM to `pcm`, then rewinds so the next next_frame()
    // delivers frame 0 exactly like a fresh open — with the audio decode now
    // off (the PCM is already out; the visual pass must not pay it twice).
    // Call once, immediately after open(). The old callers opened the file
    // twice and paid a full VIDEO decode just to reach the audio chunks —
    // seconds of main-thread stall on the reel-skip path (retail chains
    // reels instantly, SmackOpen streamed from CD).
    bool predecode_audio(std::vector<std::int16_t>& pcm);

    int audio_rate() const { return audio_rate_; }
    int audio_channels() const { return audio_channels_; }
    bool has_audio() const { return audio_rate_ > 0; }

private:
    smk_t* smk_ = nullptr;
    int w_ = 0, h_ = 0;
    double usf_ = 0.0;
    unsigned long frames_ = 0;
    unsigned long frame_ = 0;
    bool first_ = true;
    bool finished_ = false;
    int audio_rate_ = 0;
    int audio_channels_ = 0;
    int audio_depth_ = 0;
    bool audio_predecoded_ = false;   // predecode_audio ran: video pass skips PCM
    bool decode_error_ = false;       // Render failed; reel ends here

    // Append the current frame's track-0 PCM (8->16 bit widened) to `out`.
    void append_frame_audio(std::vector<std::int16_t>& out);
};

}  // namespace goc::game
