/* Navi5 — which picture stands behind the fullscreen player.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>

namespace ui {
/* The blurred cover is always there; the artist's portrait and the widescreen
 * image go over it. One decision per song: a picture ready within kWindow of the
 * song coming on screen is used, a later one waits for the next song, so nothing
 * changes in the middle of a song. No clock, artwork or drawing in here. */
struct PlayerBackground {
    static constexpr double kWindow = 3.0, kFade = 0.6;
    struct Layer {
        std::string url;   /* what is shown; empty: nothing */
        double since = 0;  /* when it began to fade in */
        bool shown() const { return !url.empty(); }
        float opacity(double now) const {
            if (!shown()) return 0.f;
            const float t = static_cast<float>(std::clamp((now - since) / kFade, 0.0, 1.0));
            return t * t * (3.f - 2.f * t);
        }
    };
    Layer portrait, wide;

    /* Every frame, before offer(). Another song, another occurrence of it, or the
     * same one from its beginning again (Previous, a seek to 0) decides anew; pause,
     * seeks, shuffle and a Next that goes nowhere do not. A picture the new song
     * has too stays, with its fade where it was. */
    void song(const std::string &id, uint64_t occurrence, double position, double now,
              const std::string &backdrop_url, const std::string &portrait_url) {
        if (!std::isfinite(position)) position = position_;
        first_ = !open_ || id != id_ || occurrence != occurrence_ || (position < 1 && position_ - position > 1);
        position_ = position;
        if (!first_) return;
        open_ = true; id_ = id; occurrence_ = occurrence; started_ = now;
        if (wide.url != backdrop_url) wide = {};
        if (portrait.url != portrait_url) portrait = {};
    }
    /* A picture ready to draw. On the song's first frame it is simply there; later in
     * the window it fades in; after it, or once the widescreen image shows, no. */
    void offer(Layer &layer, const std::string &url, double now) {
        if (layer.shown() || wide.shown() || now - started_ > kWindow) return;
        layer.url = url;
        layer.since = first_ ? now - kFade : now;
    }
    /* The player left the screen: opening it again decides anew. */
    void close() { *this = {}; }
private:
    bool open_ = false, first_ = false;
    std::string id_;
    uint64_t occurrence_ = 0;
    double position_ = 0, started_ = 0;
};
} // namespace ui
