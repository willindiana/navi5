/* Navi5 — every accepted format through the real player: content, length, seek,
 * gapless join, bit depth, cover art, refusals and damaged files.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "app/audio_player.h"
#include <algorithm>
#include <cassert>
#include <chrono>
#include <cmath>
#include <iostream>
#include <mutex>
#include <thread>
#include <vector>
extern "C" {
int sceAudioOutInit() { assert(false); return -1; }
int sceAudioOutOpen(int, int, int, unsigned, unsigned, unsigned) { assert(false); return -1; }
int sceAudioOutOutput(int, const void *) { assert(false); return -1; }
int sceAudioOutClose(int) { assert(false); return -1; }
}
using namespace std::chrono_literals;
namespace {
std::string base;
template<class F> void until(F f) {
    auto end = std::chrono::steady_clock::now() + 20s;
    while (!f()) { assert(std::chrono::steady_clock::now() < end); std::this_thread::sleep_for(1ms); }
}
struct Capture : app::AudioSink {
    std::mutex mutex;
    std::vector<float> pcm;
    bool open() override { std::lock_guard<std::mutex> lock(mutex); pcm.clear(); return true; }
    bool close() override { return true; }
    bool write(const float *p) override {
        for (int i = 0; i < 4096; ++i) assert(std::isfinite(p[i]));
        { std::lock_guard<std::mutex> lock(mutex); pcm.insert(pcm.end(), p, p + 4096); }
        std::this_thread::sleep_for(200us);
        return true;
    }
};
struct Played { app::AudioStatus status; double duration = 0; std::vector<float> pcm; };
// seek < 0 plays from the start; `next` joins a second file.
Played play(const std::string &file, double seek = -1, const std::string &next = {}) {
    Capture sink; app::AudioPlayer p(&sink); Played result;
    assert(p.start(base + "/" + file, next.empty() ? "" : base + "/" + next));
    auto over = [&] { const auto s = p.status().state; return s == app::AudioState::ended || s == app::AudioState::error; };
    if (seek >= 0) {
        until([&] { return over() || p.status().state == app::AudioState::playing; });
        p.pause(); std::this_thread::sleep_for(5ms);
        assert(p.seek(seek)); until([&] { return !p.status().seeking; });
        if (p.status().seek_failed) std::cerr << file << ": seek failed\n";
        assert(!p.status().seek_failed);
        p.resume();
    }
    until([&] {
        const auto s = p.status(); result.duration = std::max(result.duration, s.duration);
        if (!next.empty() && s.next_track == 1) p.queue_next("", 1);
        return over();
    });
    result.status = p.status();
    std::lock_guard<std::mutex> lock(sink.mutex);
    result.pcm = sink.pcm;
    if (next.empty()) result.pcm.resize(std::min(result.pcm.size(), size_t(std::llround((result.status.position - std::max(0., seek)) * 48000)) * 2));
    return result;
}
void good(const std::string &file, const Played &p) {
    if (p.status.state != app::AudioState::ended) std::cerr << file << ": " << p.status.error << '\n';
    assert(p.status.state == app::AudioState::ended);
}
double difference(const std::vector<float> &a, size_t from, const std::vector<float> &b, size_t count) {
    assert(a.size() >= from + count && b.size() >= count);
    double worst = 0;
    for (size_t i = 0; i < count; ++i) worst = std::max(worst, std::abs(double(a[from + i]) - b[i]));
    return worst;
}
}
int main(int argc, char **argv) {
    assert(argc == 2); base = argv[1];
    const auto reference = play("reference.flac"), next = play("next.flac");
    good("reference.flac", reference); good("next.flac", next);
    assert(std::abs(reference.status.position - 3.17) < .001);
    // Lossless: the same samples as FLAC, at any depth of container.
    for (const char *file : {"alac.m4a", "pcm.wav", "pcm.aiff", "pack.wv", "flac.mka", "pcm.mka",
                             "cover.m4a", "cover.aiff", "cover.mka", "video.mka"}) {
        const auto p = play(file); good(file, p);
        assert(p.pcm.size() == reference.pcm.size() && std::abs(p.duration - 3.17) < .1);
        assert(difference(reference.pcm, 0, p.pcm, p.pcm.size()) < 1e-6);
    }
    // Lossy: the right sound for the right time.
    for (const char *file : {"vorbis.ogg", "vorbis.webm", "opus.webm", "aac.mka", "one.wma", "two.wma"}) {
        const auto p = play(file); good(file, p);
        float peak = 0; for (float v : p.pcm) peak = std::max(peak, std::abs(v));
        if (!(std::abs(p.status.position - 3.17) < .15 && std::abs(p.duration - 3.17) < .15 && peak > .2 && peak < .6))
            std::cerr << file << ": position " << p.status.position << " duration " << p.duration << " peak " << peak << '\n';
        assert(std::abs(p.status.position - 3.17) < .15 && std::abs(p.duration - 3.17) < .15 && peak > .2 && peak < .6);
    }
    // Seek lands on the exact sample, near the start, in the middle and near the
    // end; the join to the next song adds and drops nothing.
    for (const char *file : {"alac.m4a", "pcm.wav", "pcm.aiff", "pack.wv", "flac.mka", "vorbis.ogg", "opus.webm", "one.wma", "two.wma"}) {
        const auto whole = play(file); good(file, whole);
        for (double target : {0., .125, 2., 3.}) {
            const auto p = play(file, target); good(file, p);
            const size_t from = size_t(target * 48000) * 2;
            assert(from + p.pcm.size() == whole.pcm.size() && difference(whole.pcm, from, p.pcm, p.pcm.size()) == 0);
        }
        const auto joined = play(file, -1, "next.flac"); good(file, joined);
        assert(joined.status.track == 1 && difference(joined.pcm, 0, whole.pcm, whole.pcm.size()) == 0);
        assert(difference(joined.pcm, whole.pcm.size(), next.pcm, next.pcm.size()) == 0);
        const auto after = play("next.flac", -1, file); good(file, after);
        assert(after.status.track == 1 && difference(after.pcm, next.pcm.size(), whole.pcm, whole.pcm.size()) == 0);
    }
    // More than 16 bits really arrive. The 16-bit file proves the tone needs them.
    auto power = [](const Played &p) { double sum = 0; for (float v : p.pcm) sum += double(v) * v; return std::sqrt(sum / p.pcm.size()); };
    for (const char *file : {"quiet24.wav", "quietf32.wav", "quiet24.aiff", "quiet24.m4a", "quiet24.wv"}) {
        const auto p = play(file); good(file, p);
        if (!(power(p) > 2.3e-6 && power(p) < 2.7e-6)) std::cerr << file << ": level " << power(p) << '\n';
        assert(power(p) > 2.3e-6 && power(p) < 2.7e-6);
    }
    { const auto p = play("quiet16.wav"); good("quiet16.wav", p); assert(power(p) < 1e-7); }
    for (const char *file : {"surround.wav", "eight.wav"}) {
        const auto p = play(file); good(file, p); assert(std::abs(p.status.position - 1) < .01 && power(p) > .01);
    }
    for (const char *file : {"refused.tta", "refused.wav", "refused.mka", "refused.ac3", "refused.caf"}) {
        const auto p = play(file);
        if (p.status.state != app::AudioState::error) std::cerr << file << " was played\n";
        assert(p.status.state == app::AudioState::error && p.status.http_status == 0 && p.pcm.empty());
        assert(p.status.error_code == app::AudioError::demux || p.status.error_code == app::AudioError::decode);
    }
    // Damage ends in an error about the file, or in less sound: never in a crash, a
    // hang, a network error or more than the file held.
    for (const char *kind : {"cut-", "broken-", "header-"})
        for (const char *file : {"alac.m4a", "pcm.wav", "pcm.aiff", "pack.wv", "flac.mka", "vorbis.ogg", "opus.webm", "two.wma"}) {
            const auto p = play(std::string(kind) + file);
            if (p.status.state == app::AudioState::error && p.status.error_code != app::AudioError::demux &&
                p.status.error_code != app::AudioError::decode) std::cerr << kind << file << ": " << p.status.error << '\n';
            assert(p.status.state == app::AudioState::ended || p.status.error_code == app::AudioError::demux ||
                   p.status.error_code == app::AudioError::decode);
            if (std::string(kind) == "cut-") assert(p.status.position < 2);
        }
    std::cout << "PASS: ALAC, Vorbis, WAV, AIFF, WavPack, WMA, MKA, WebM: content, length, exact seek and join, 24-bit, cover art, refusals, damage\n";
}
