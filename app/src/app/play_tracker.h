/* Navi5 — decides when a listen counts as a play. No clock, threads or network.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#pragma once
#include "app/audio_player.h"
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace app {

/* A play counts once, after half the track or four minutes was heard, whichever
 * comes first. Heard means audio that came out: position may jump (seek), so
 * only forward progress that fits in the time passed is added up.
 *
 * A play is one occurrence of one audio session (start()), never a song ID, so
 * repeats and duplicates stay apart. Playback revisions do not separate plays:
 * a Next that has nowhere to go bumps the revision while the song goes on. */
class PlayTracker {
public:
    static constexpr double max_threshold = 240; // seconds
    /* Position is published per 43 ms block and read about every 100 ms, so
     * progress may run ahead of the clock by this much in total. */
    static constexpr double slack = 0.5;

    struct Report {
        bool now_playing = false; // This occurrence just became audible.
        bool played = false;      // This occurrence just earned its play.
        double age = 0;           // Seconds since it became audible.
    };

    /* A new audio session begins at occurrence 0. */
    void start(double now)
    {
        active_ = restarting_ = false;
        last_ = now; span_ = 0; allowance_ = slack;
    }
    /* A seek to 0 meant as "play this again" was admitted. It becomes a new play
     * only once the position really went back; a failed seek changes nothing. */
    void restart() { restarting_ = active_; }

    /* Call for every occurrence in order, also for those the player has already
     * left behind (occurrence < status.track): they ended by themselves since the
     * last look, because every other way out goes through start(). `now` is
     * monotonic seconds, `song_duration` the metadata duration or 0. */
    Report observe(double now, const AudioStatus &status, uint64_t occurrence, double song_duration)
    {
        if (now > last_) {
            span_ = now - last_; last_ = now;
            allowance_ = std::min(allowance_, slack) + span_;
        }
        if (!active_ || occurrence != occurrence_) begin(occurrence);
        if (status.state == AudioState::stopped || status.state == AudioState::opening) return {};
        double gain = 0, since = 0;
        if (occurrence < status.track) {
            // Its remainder and its successors shared the time since the last look.
            const double available = std::max(0.0, span_ - std::max(0.0, status.position));
            const double length = duration_ > 0 ? duration_ : song_duration;
            const double rest = length > 0 ? std::max(0.0, length - position_) :
                status.track - occurrence == 1 ? available : 0;
            gain = std::min(rest, available);
            span_ -= gain; position_ += gain;
            since = std::max(0.0, status.position);
        } else if (occurrence == status.track) {
            if (std::isfinite(status.duration) && status.duration > 0) duration_ = status.duration;
            const double moved = status.position - position_;
            if (restarting_ && !status.seeking) {
                restarting_ = false;
                if (moved < 0 && status.position <= allowance_) begin(occurrence, status.position);
            }
            gain = status.position - position_;
            if (!(gain > 0 && gain <= allowance_)) gain = 0; // Seek, or no progress.
            position_ = status.position;
        } // else: failed before any of it was heard.
        allowance_ = std::max(0.0, allowance_ - gain);
        Report report;
        if (gain > 0 && heard_ <= 0) started_ = now - since - gain;
        heard_ += gain;
        if (!announced_ && heard_ > 0 && occurrence == status.track &&
            status.state == AudioState::playing && !status.buffering && !status.seeking)
            report.now_playing = announced_ = true;
        const double length = duration_ > 0 ? duration_ : song_duration;
        const double threshold = length > 0 ? std::min(length / 2, max_threshold) : max_threshold;
        if (!counted_ && heard_ > 0 && heard_ + 1e-6 >= threshold) report.played = counted_ = true;
        if (heard_ > 0) report.age = now - started_;
        return report;
    }

private:
    void begin(uint64_t occurrence, double position = 0)
    {
        active_ = true; occurrence_ = occurrence;
        restarting_ = announced_ = counted_ = false;
        heard_ = started_ = duration_ = 0; position_ = position;
    }

    bool active_ = false, restarting_ = false, announced_ = false, counted_ = false;
    uint64_t occurrence_ = 0;
    double last_ = 0;      // Time of the last look.
    double span_ = 0;      // Time since the look before, not yet given to an occurrence.
    double allowance_ = 0; // Most progress that can be real by now.
    double heard_ = 0, started_ = 0, position_ = 0, duration_ = 0;
};

} // namespace app
