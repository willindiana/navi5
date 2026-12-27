/* Navi5 — songs only the server can convert: the switch to FLAC, seeks, drops, joins,
 * length, play reports, and when not to switch. SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "app/audio_failure.h"
#include "app/smoke_session.h"
#include "app/stream_source.h"
#include <algorithm>
#include <cassert>
#include <chrono>
#include <cmath>
#include <iostream>
#include <mutex>
#include <thread>
#include <vector>
#include <curl/curl.h>
using namespace std::chrono_literals;
namespace {
std::string base;
std::mutex output_mutex;
std::vector<float> output; // Everything the console was given.
std::atomic<int> pace_us{200};
std::string doing;
template<class F> void until(F f) {
    auto end = std::chrono::steady_clock::now() + 20s;
    while (!f()) {
        if (std::chrono::steady_clock::now() > end) { std::cerr << "timed out: " << doing << '\n'; assert(false); }
        std::this_thread::sleep_for(1ms);
    }
}
std::string stream(const std::string &id) { return base + "/rest/stream?u=me&t=1&s=2&f=json&id=" + id + "&format=raw"; }
// Requests since the last call, in order, as id:format[@offset][+range].
std::string asked() {
    std::string body; CURL *c = curl_easy_init();
    curl_easy_setopt(c, CURLOPT_URL, (base + "/requests").c_str());
    curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, +[](char *p, size_t size, size_t n, void *to) { static_cast<std::string *>(to)->append(p, size * n); return size * n; });
    curl_easy_setopt(c, CURLOPT_WRITEDATA, &body);
    const auto rc = curl_easy_perform(c); assert(rc == CURLE_OK); curl_easy_cleanup(c);
    return body;
}
void expect_asked(const std::string &wanted) {
    const auto got = asked();
    if (got != wanted) std::cerr << "asked for \"" << got << "\", not \"" << wanted << "\"\n";
    assert(got == wanted);
}
bool over(const app::AudioPlayer &p) { const auto s = p.status().state; return s == app::AudioState::ended || s == app::AudioState::error; }
std::vector<float> heard(double seconds) {
    std::lock_guard<std::mutex> lock(output_mutex);
    auto pcm = output; pcm.resize(std::min(pcm.size(), size_t(std::llround(seconds * 48000)) * 2));
    return pcm;
}
void clear() { std::lock_guard<std::mutex> lock(output_mutex); output.clear(); }
void ends(app::AudioPlayer &p) {
    until([&] { if (p.status().next_track == 1) p.queue_next("", 1); return over(p); });
    if (p.status().state != app::AudioState::ended) std::cerr << "error: " << p.status().error << " curl " << p.status().curl_result << " HTTP " << p.status().http_status << " after " << asked() << '\n';
    assert(p.status().state == app::AudioState::ended);
}
// `pcm` is `whole` from frame `from`; resampling starts anew where a conversion starts,
// so the first `settle` frames may differ a little.
void same(const std::vector<float> &whole, size_t from, const std::vector<float> &pcm, size_t settle = 0, double tolerance = 1e-6) {
    if (pcm.size() / 2 + from != whole.size() / 2) std::cerr << "frames " << pcm.size() / 2 << " from " << from << " of " << whole.size() / 2 << '\n';
    assert(pcm.size() / 2 + from == whole.size() / 2);
    for (size_t i = 0; i < pcm.size(); ++i) {
        const double off = std::abs(double(pcm[i]) - whole[from * 2 + i]);
        if (off > (i / 2 < settle ? .3 : tolerance)) { std::cerr << "frame " << i / 2 << " is off by " << off << '\n'; assert(false); }
    }
}
}
extern "C" {
int sceAudioOutInit() { return 0; }
int sceAudioOutOpen(int, int, int, unsigned, unsigned, unsigned) { clear(); return 1; }
int sceAudioOutOutput(int, const void *p) {
    { std::lock_guard<std::mutex> lock(output_mutex); auto pcm = static_cast<const float *>(p); output.insert(output.end(), pcm, pcm + 4096); }
    std::this_thread::sleep_for(std::chrono::microseconds(pace_us.load()));
    return 0;
}
int sceAudioOutClose(int) { return 0; }
}
namespace {
void urls() {
    const std::string raw = "https://h/rest/stream?u=a&t=b&s=c&f=json&id=x%261&format=raw";
    assert(app::converted_url(raw) == "https://h/rest/stream?u=a&t=b&s=c&f=json&id=x%261&format=flac");
    assert(app::converted_url(raw, 7) == "https://h/rest/stream?u=a&t=b&s=c&f=json&id=x%261&format=flac&timeOffset=7");
    assert(app::converted_url("https://h/song.flac").empty());
    app::ConvertedSongs songs; songs.add(raw);
    assert(songs.has("https://h/rest/stream?u=a&t=other&s=salt&f=json&id=x%261&format=raw"));
    assert(!songs.has("https://h/rest/stream?u=a&t=b&s=c&f=json&id=x&format=raw") && !songs.has("https://i/rest/stream?u=a&t=b&s=c&f=json&id=x%261&format=raw"));
}
void player() {
    std::vector<float> whole, next;
    app::AudioPlayer p;
    auto play = [&](const std::string &id, const std::string &after = {}) { doing = id; const bool ok = p.start(stream(id), after.empty() ? "" : stream(after)); assert(ok); };
    auto seek = [&](double to) {
        doing += " seek " + std::to_string(to);
        until([&] { const auto s = p.status().state; return s == app::AudioState::playing || s == app::AudioState::paused; });
        p.pause(); std::this_thread::sleep_for(10ms);
        const bool ok = p.seek(to); assert(ok); until([&] { return !p.status().seeking; });
        return !p.status().seek_failed;
    };
    // A file that plays here is never converted.
    play("song"); ends(p); whole = heard(p.status().position); expect_asked("song:raw");
    assert(std::abs(p.status().duration - 6.17) < .001);
    play("next"); ends(p); next = heard(p.status().position); expect_asked("next:raw");

    // Refused: the same song as FLAC, same occurrence; from then on straight away.
    play("tta"); ends(p); same(whole, 0, heard(p.status().position)); expect_asked("tta:raw tta:flac");
    assert(p.status().track == 0 && std::abs(p.status().duration - 6.17) < .01 && p.status().http_status == 0);
    play("tta"); ends(p); expect_asked("tta:flac");

    // Joins on both sides, prefetched: no gap, nothing lost.
    auto joined = [](std::vector<float> a, const std::vector<float> &b) { a.insert(a.end(), b.begin(), b.end()); return a; };
    play("join", "next"); ends(p); same(joined(whole, next), 0, heard((whole.size() + next.size()) / 96000.)); assert(p.status().track == 1);
    play("next", "join2"); ends(p); same(joined(next, whole), 0, heard((whole.size() + next.size()) / 96000.)); assert(p.status().track == 1);
    asked();

    // Seeking a fresh conversion: a new one from that second, on the exact frame.
    for (double to : {0., .4, 2.5, 4., 1.25, 6.1}) {
        play("tta"); assert(seek(to)); assert(std::abs(p.status().position - to) < 1e-9 && std::abs(p.status().duration - 6.17) < .01);
        p.resume(); ends(p); same(whole, std::llround(to * 48000), heard(p.status().position - to), 200, 1e-4);
        const std::string second = std::to_string(int(to));
        expect_asked(to < 1 ? "tta:flac tta:flac" : "tta:flac tta:flac+range tta:flac@" + second);
    }
    // Several in a row, also back to the start; past the end is refused and changes nothing.
    play("tta"); assert(seek(3)); assert(seek(5.5)); assert(seek(0)); assert(!seek(6.5));
    assert(p.status().state == app::AudioState::paused && p.status().position == 0);
    p.resume(); ends(p); same(whole, 0, heard(p.status().position)); asked();
    // Once the server has it whole, ranges work and nothing is converted again.
    play("cached"); assert(seek(2.5)); p.resume(); ends(p); same(whole, 120000, heard(p.status().position - 2.5));
    expect_asked("cached:raw cached:flac cached:flac+range");
    // The successor is rebuilt after a seek and still joins.
    play("tta", "next"); assert(seek(5)); p.resume(); ends(p);
    same(joined(whole, next), 240000, heard((whole.size() + next.size()) / 96000. - 5), 200, 1e-4); asked();

    // A broken connection continues on the next frame, twice; one that ends as if it
    // were complete is noticed by the length. Nothing is repeated or left out.
    for (const char *id : {"drop", "cut"}) {
        play(id); ends(p); same(whole, 0, heard(p.status().position), 0, .02);
        const auto requests = asked(); assert(requests.find("@") != std::string::npos);
    }
    // Dropped while paused, as an idle connection is.
    play("drop2"); until([&] { return p.status().position > .2; }); p.pause(); std::this_thread::sleep_for(100ms); p.resume();
    ends(p); same(whole, 0, heard(p.status().position), 0, .02); asked();
    // No server any more: a network failure, after what had arrived.
    play("deaf"); until([&] { return over(p); });
    assert(app::audio_failure(p.status()) == app::AudioFailure::network && p.status().position > 1 && p.status().position < 6); asked();
    // Shorter than its tag says: one look for more, then it is simply over.
    play("short"); ends(p); same(whole, 0, heard(p.status().position)); expect_asked("short:raw short:flac short:flac+range short:flac@6");
    // Nobody knows the length: it plays to the end, but a seek is refused.
    play("unknown"); assert(!seek(2)); p.resume(); ends(p); same(whole, 0, heard(p.status().position)); assert(p.status().duration == 0); asked();

    // The server cannot convert it either: about the song. Tried once.
    for (const char *id : {"empty", "broken", "message"}) {
        play(id); until([&] { return over(p); });
        assert(app::audio_failure(p.status()) == app::AudioFailure::unplayable && p.status().position == 0);
        expect_asked(std::string(id) + ":raw " + id + ":flac");
    }
    // About the connection or the account: reported as that.
    for (auto [id, failure] : {std::pair{"denied", app::AudioFailure::auth}, {"busy", app::AudioFailure::server}, {"hangup", app::AudioFailure::network}}) {
        play(id); until([&] { return over(p); });
        assert(app::audio_failure(p.status()) == failure); expect_asked(std::string(id) + ":raw " + id + ":flac");
    }
    // Never because of the network.
    play("offline"); until([&] { return over(p); });
    assert(app::audio_failure(p.status()) == app::AudioFailure::network); expect_asked("offline:raw");

    // Raw AAC has no length of its own; the server knows it. Seeking and the end hold.
    play("guess"); assert(seek(19)); assert(std::abs(p.status().duration - 20.02) < .01);
    p.resume(); ends(p); assert(p.status().position > 19.9 && p.status().position < 20.2);
    assert(asked().find("flac") == std::string::npos);
}
// The whole app path: one play per occurrence, however the song was fetched.
void reports() {
    using C = app::smoke::Command;
    struct Log { std::mutex m; std::vector<std::string> seen; };
    auto log = std::make_shared<Log>();
    auto box = std::make_shared<app::smoke::Mailbox>();
    const bool started = app::smoke::start_worker(box, [](const std::string &url) {
        const char *album = R"(,"album":{"id":"al","song":[{"id":"worker","title":"W","duration":6},{"id":"none-empty","title":"E"},{"id":"next","title":"N"}]})";
        return subsonic::HttpResponse{200, std::string(R"({"subsonic-response":{"status":"ok")") + (url.find("getAlbum?") != std::string::npos ? album : "") + "}}", {}};
    }, {}, [log](const std::string &, const std::string &url, const std::vector<std::string> &, const std::string &) {
        const auto at = url.find("&id=") + 4;
        std::lock_guard<std::mutex> l(log->m);
        log->seen.push_back((url.find("submission=true") != std::string::npos ? "p:" : "n:") + url.substr(at, url.find('&', at) - at));
        return subsonic::HttpResponse{200, R"({"subsonic-response":{"status":"ok"}})", {}};
    });
    assert(started);
    auto send = [&](C c) { c.generation = box->generation; c.playback_revision = box->playback_revision; const bool ok = box->send(std::move(c)); assert(ok); };
    auto count = [&](const std::string &what) { std::lock_guard<std::mutex> l(log->m); return std::count(log->seen.begin(), log->seen.end(), what); };
    auto state = [&](const char *title, app::AudioState wanted) {
        until([&] { std::lock_guard<std::mutex> l(box->mutex); return box->title == title && box->audio.state == wanted; });
    };
    pace_us = 42000; // Real time: only then does listening count.
    box->reset();
    C login; login.kind = C::Login; login.server = base; login.username = "me"; login.password = "fixture"; send(login);
    until([&] { std::lock_guard<std::mutex> l(box->mutex); return !box->results.empty(); });
    C play; play.kind = C::Play; play.play.context_id = "al"; play.play.song_id = "worker";
    // Skipping most of it by a seek is no play, though the end is heard.
    send(play); state("W", app::AudioState::playing);
    until([&] { std::lock_guard<std::mutex> l(box->mutex); return box->audio.position > .5; });
    C seek; seek.kind = C::Seek; seek.seconds = 5; { std::lock_guard<std::mutex> l(box->mutex); seek.track = box->audio.track; } send(seek);
    state("N", app::AudioState::playing); // Past a song neither side can play.
    { std::lock_guard<std::mutex> l(box->mutex); assert(box->skipped == 1 && box->skipped_title == "E"); }
    until([&] { return count("p:next") == 1; });
    assert(count("n:worker") == 1 && count("p:worker") == 0);
    // Heard to the end: exactly one.
    send(play); state("W", app::AudioState::playing); state("N", app::AudioState::playing);
    until([&] { return count("p:next") == 2; });
    assert(count("n:worker") == 2 && count("p:worker") == 1 && !count("n:none-empty") && !count("p:none-empty"));
    { std::lock_guard<std::mutex> l(box->mutex); box->quit = true; box->wake.notify_all(); box->browse_wake.notify_all(); }
    std::weak_ptr<app::smoke::Mailbox> gone = box; box.reset(); until([&] { return gone.expired(); });
}
}
int main(int argc, char **argv) {
    assert(argc == 2); base = argv[1];
    urls(); player(); reports();
    std::cout << "PASS: conversion only when needed and only once; exact seeks, joins and recovery; length from the server; plays counted once\n";
}
