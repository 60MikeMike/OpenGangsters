#include "game/smk_player.h"

#include <cstdio>

extern "C" {
#include "smacker.h"
}

namespace goc::game {

SmkPlayer::~SmkPlayer() { close(); }

void SmkPlayer::close() {
    if (smk_) {
        smk_close(reinterpret_cast<smk>(smk_));
        smk_ = nullptr;
    }
    finished_ = false;
    first_ = true;
    audio_predecoded_ = false;
    decode_error_ = false;
}

bool SmkPlayer::open(const std::string& path) {
    close();
    smk s = smk_open_file(path.c_str(), SMK_MODE_MEMORY);
    if (!s) return false;

    unsigned long w = 0, h = 0, frames = 0, cur = 0;
    unsigned char scale = 0;
    double usf = 0.0;
    smk_info_all(s, &cur, &frames, &usf);
    smk_info_video(s, &w, &h, &scale);

    unsigned char track_mask = 0, channels[7] = {}, depth[7] = {};
    unsigned long rate[7] = {};
    smk_info_audio(s, &track_mask, channels, depth, rate);

    smk_enable_video(s, 1);
    if (track_mask & 1) smk_enable_audio(s, 0, 1);

    smk_ = reinterpret_cast<smk_t*>(s);
    w_ = static_cast<int>(w);
    h_ = static_cast<int>(h);
    usf_ = usf > 0.0 ? usf : 1000000.0 / 15.0;
    frames_ = frames;
    frame_ = 0;
    first_ = true;
    finished_ = false;
    if (track_mask & 1) {
        audio_rate_ = static_cast<int>(rate[0]);
        audio_channels_ = channels[0] ? channels[0] : 1;
        audio_depth_ = depth[0] ? depth[0] : 8;
    } else {
        audio_rate_ = 0;
        audio_channels_ = 0;
        audio_depth_ = 0;
    }
    return true;
}

void SmkPlayer::append_frame_audio(std::vector<std::int16_t>& out) {
    smk s = reinterpret_cast<smk>(smk_);
    const unsigned char* a = smk_get_audio(s, 0);
    const unsigned long n = smk_get_audio_size(s, 0);
    if (!a || n == 0) return;
    if (audio_depth_ >= 16) {
        const std::size_t samples = n / 2;
        const auto* s16 = reinterpret_cast<const std::int16_t*>(a);
        out.insert(out.end(), s16, s16 + samples);
    } else {
        for (unsigned long i = 0; i < n; ++i)
            out.push_back(static_cast<std::int16_t>(
                (static_cast<int>(a[i]) - 128) << 8));
    }
}

bool SmkPlayer::predecode_audio(std::vector<std::int16_t>& pcm) {
    if (!smk_ || !first_) return false;   // only straight after open()
    smk s = reinterpret_cast<smk>(smk_);
    if (audio_rate_ > 0) {
        // Video decode off: smk_render skips the palette record AND the
        // video plane for every frame of this walk, so the walk costs the
        // audio Huffman decode only (~100x cheaper than the old full-decode
        // probe on the big INTRO reel). Because no palette record runs, the
        // internal palette stays pristine and the rewound frame 0 below
        // decodes byte-identically to a fresh open.
        smk_enable_video(s, 0);
        char rc = smk_first(s);
        while (rc == SMK_MORE || rc == SMK_LAST) {
            append_frame_audio(pcm);
            if (rc == SMK_LAST) break;
            rc = smk_next(s);
        }
        smk_enable_audio(s, 0, 0);
        smk_enable_video(s, 1);
        // A render failure mid-walk (corrupt interior chunk in a
        // reel that OPENED fine — the hardened decoder now errors instead
        // of writing out of bounds) is END-OF-REEL: latch the error so the
        // caller skips this reel like a missing/truncated one. The partial
        // PCM stays in `pcm`; callers that honor the false return discard
        // it.
        if (rc < 0) {
            decode_error_ = true;
            finished_ = true;
            return false;
        }
    }
    audio_predecoded_ = true;
    // Rewind: the next next_frame() runs smk_first() again and delivers
    // frame 0; MEMORY mode keeps every chunk in RAM so this re-render is
    // just the frame-0 decode.
    first_ = true;
    frame_ = 0;
    finished_ = false;
    return true;
}

bool SmkPlayer::next_frame(present::Framebuffer& out,
                           std::vector<std::int16_t>& audio_out) {
    if (!smk_ || finished_) return false;
    smk s = reinterpret_cast<smk>(smk_);

    char rc;
    if (first_) {
        rc = smk_first(s);
        first_ = false;
    } else {
        rc = smk_next(s);
    }
    if (rc < 0) {   // decode error: treat as end-of-reel, latched
        decode_error_ = true;
        finished_ = true;
        return false;
    }

    // Video: 256-colour indices + a 768-byte palette -> RGBA.
    const unsigned char* pal = smk_get_palette(s);
    const unsigned char* vid = smk_get_video(s);
    if (pal && vid && w_ > 0 && h_ > 0) {
        out.w = w_;
        out.h = h_;
        out.px.resize(static_cast<std::size_t>(w_) * h_);
        for (std::size_t i = 0; i < out.px.size(); ++i) {
            const unsigned char idx = vid[i];
            out.px[i] = goc::assets::Rgba{pal[idx * 3 + 0], pal[idx * 3 + 1],
                                          pal[idx * 3 + 2], 255};
        }
    }

    // Audio: track 0 PCM (8 or 16 bit) -> s16 interleaved. Skipped once
    // predecode_audio() extracted the whole track (the disabled track's
    // last-rendered buffer would repeat stale pass-1 samples otherwise).
    if (audio_rate_ > 0 && !audio_predecoded_) append_frame_audio(audio_out);

    ++frame_;
    if (frame_ >= frames_) finished_ = true;   // last frame delivered
    return true;
}

}  // namespace goc::game
