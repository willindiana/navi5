/* Navi5 — which failures skip a song, how many in a row, and what the queue, pause,
 * play reports and history make of it. Fakes only: no server, decoder or console.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "app/audio_failure.h"
#include "app/smoke_session.h"
#include "app/stream_source.h"
#include <atomic>
#include <cassert>
#include <chrono>
#include <cstdio>
#include <mutex>
#include <thread>

using app::AudioError;
using app::AudioState;
using std::chrono::milliseconds;

// The worker only sees FakePlayer below; the real backend is not linked.
namespace app {
AudioPlayer::AudioPlayer(AudioSink *) {}
AudioPlayer::~AudioPlayer() {}
bool AudioPlayer::start(std::string, std::string) { assert(false); return false; }
bool AudioPlayer::queue_next(std::string, uint64_t) { assert(false); return false; }
bool AudioPlayer::replace_next(std::string, uint64_t) { assert(false); return false; }
void AudioPlayer::stop() {}
void AudioPlayer::pause() {}
void AudioPlayer::resume() {}
AudioStatus AudioPlayer::status() const { return {}; }
bool AudioPlayer::seek(double, uint64_t) { assert(false); return false; }
std::shared_ptr<std::atomic<bool>> AudioPlayer::cancel_flag() { return {}; }
}

namespace {
template <class F> bool eventually(F f)
{
    const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (!f()) {
        if (std::chrono::steady_clock::now() > end) return false;
        std::this_thread::sleep_for(milliseconds(2));
    }
    return true;
}
void rest(int ms) { std::this_thread::sleep_for(milliseconds(ms)); }

std::string id_of(const std::string &url)
{
    const auto at = url.find("&id=");
    return at == std::string::npos ? "" : url.substr(at + 4, url.find('&', at + 4) - at - 4);
}

// Fails songs by the first letters of their ID, before any of them is heard.
struct FakePlayer : app::AudioPlayer {
    std::mutex m;
    app::AudioStatus s;
    std::string next; bool known = false;
    std::vector<std::string> starts;
    std::atomic<bool> hold_open{false}; // Songs stay opening until released.
    std::string opening;
    std::shared_ptr<std::atomic<bool>> flag = std::make_shared<std::atomic<bool>>(false);
    static bool fails(const std::string &id, app::AudioStatus &s)
    {
        s.error = "x";
        if (id.rfind("bad", 0) == 0) s.error_code = AudioError::demux;
        else if (id.rfind("gone", 0) == 0) s.error_code = AudioError::missing;
        else if (id.rfind("lost", 0) == 0) { s.error_code = AudioError::transport; s.http_status = 404; }
        else if (id.rfind("net", 0) == 0) { s.error_code = AudioError::transport; s.curl_result = 7; }
        else if (id.rfind("e500", 0) == 0) { s.error_code = AudioError::transport; s.http_status = 500; }
        else if (id.rfind("auth", 0) == 0) { s.error_code = AudioError::auth; s.http_status = 403; }
        else if (id.rfind("page", 0) == 0) s.error_code = AudioError::server;
        else if (id.rfind("out", 0) == 0) s.error_code = AudioError::output;
        else { s.error.clear(); return false; }
        s.state = AudioState::error;
        return true;
    }
    void open(const std::string &id) { if (!fails(id, s)) { if (s.state == AudioState::opening) s.state = AudioState::playing; s.duration = 0.6; } }
    bool start(std::string url, std::string after) override
    {
        std::lock_guard<std::mutex> l(m); starts.push_back(id_of(url)); s = {}; s.state = AudioState::opening;
        next = std::move(after); known = true; opening = id_of(url);
        if (!hold_open) open(opening);
        return true;
    }
    void release() { hold_open = false; std::lock_guard<std::mutex> l(m); open(opening); }
    bool queue_next(std::string url, uint64_t track) override
    {
        std::lock_guard<std::mutex> l(m); if (known || track != s.next_track) return false;
        next = std::move(url); known = true; return true;
    }
    bool replace_next(std::string url, uint64_t) override { std::lock_guard<std::mutex> l(m); next = std::move(url); return true; }
    void stop() override { std::lock_guard<std::mutex> l(m); s = {}; }
    void pause() override { std::lock_guard<std::mutex> l(m); if (s.state == AudioState::playing || s.state == AudioState::opening) s.state = AudioState::paused; }
    void resume() override { std::lock_guard<std::mutex> l(m); if (s.state == AudioState::paused) s.state = AudioState::playing; }
    bool seek(double to, uint64_t) override { std::lock_guard<std::mutex> l(m); s.position = to; return true; }
    app::AudioStatus status() const override
    {
        auto &self = const_cast<FakePlayer &>(*this); std::lock_guard<std::mutex> l(self.m); return s;
    }
    std::shared_ptr<std::atomic<bool>> cancel_flag() override { return flag; }
    // Real time must have passed for the play tracker to believe progress.
    void hear(double seconds) { rest(int(seconds * 1000) + 50); std::lock_guard<std::mutex> l(m); s.position += seconds; }
    void advance()
    {
        std::lock_guard<std::mutex> l(m); assert(known);
        if (next.empty()) { s.state = AudioState::ended; return; }
        if (fails(id_of(next), s)) { s.error_track = s.track + 1; s.next_track = s.track + 1; return; }
        ++s.track; s.next_track = s.track; s.position = 0; known = false;
    }
    void break_now() { std::lock_guard<std::mutex> l(m); s.state = AudioState::error; s.error = "x"; s.error_code = AudioError::decode; s.error_track = s.track; }
    std::string played() { std::lock_guard<std::mutex> l(m); std::string all; for (const auto &id : starts) all += id + " "; return all; }
    size_t started() { std::lock_guard<std::mutex> l(m); return starts.size(); }
};

struct Session {
    std::shared_ptr<app::smoke::Mailbox> box = std::make_shared<app::smoke::Mailbox>();
    std::shared_ptr<FakePlayer> player = std::make_shared<FakePlayer>();
    // Reported "now playing" (n:) and plays (p:), kept by the detached reporter too.
    struct Log { std::mutex m; std::vector<std::string> seen; };
    std::shared_ptr<Log> log = std::make_shared<Log>();
    explicit Session(const std::string &ids) // Comma-separated; the title is the ID in capitals.
    {
        std::string songs;
        for (size_t at = 0; at < ids.size();) {
            const auto end = std::min(ids.find(',', at), ids.size());
            const auto id = ids.substr(at, end - at);
            songs += std::string(songs.empty() ? "" : ",") + "{\"id\":\"" + id + "\",\"title\":\"" + title(id) + "\"}";
            at = end + 1;
        }
        const bool started = app::smoke::start_worker(box, [songs](const std::string &url) {
            std::string body;
            if (url.find("getAlbum?") != std::string::npos) body = ",\"album\":{\"id\":\"al\",\"name\":\"Album\",\"song\":[" + songs + "]}";
            return subsonic::HttpResponse{200, "{\"subsonic-response\":{\"status\":\"ok\"" + body + "}}", {}};
        }, player, [log = log](const std::string &, const std::string &url, const std::vector<std::string> &, const std::string &) {
            std::lock_guard<std::mutex> l(log->m);
            log->seen.push_back((url.find("submission=true") != std::string::npos ? "p:" : "n:") + id_of(url));
            return subsonic::HttpResponse{200, R"({"subsonic-response":{"status":"ok"}})", {}};
        });
        assert(started);
        box->reset();
        app::smoke::Command c; c.kind = app::smoke::Command::Login; c.server = "https://example.invalid";
        c.username = "me"; c.password = "fixture"; command(std::move(c));
        assert(eventually([&] { std::lock_guard<std::mutex> l(box->mutex); return !box->results.empty() && box->results.back().ok; }));
    }
    ~Session()
    {
        { std::lock_guard<std::mutex> l(box->mutex); box->quit = true; box->wake.notify_all(); box->browse_wake.notify_all(); }
        rest(150);
    }
    static std::string title(std::string id) { for (char &c : id) if (c >= 'a' && c <= 'z') c -= 'a' - 'A'; return id; }
    void command(app::smoke::Command c) { c.generation = box->generation; c.playback_revision = box->playback_revision; const bool sent = box->send(std::move(c)); assert(sent); }
    void command(app::smoke::Command::Kind kind) { app::smoke::Command c; c.kind = kind; command(std::move(c)); }
    void play(const std::string &id, size_t at = 0)
    {
        app::smoke::Command c; c.kind = app::smoke::Command::Play; c.play.context_id = "al"; c.play.song_id = id; c.play.occurrence = at;
        command(std::move(c));
    }
    bool shows(const std::string &id, AudioState state = AudioState::playing)
    {
        const bool ok = eventually([&] { std::lock_guard<std::mutex> l(box->mutex); return box->title == title(id) && box->audio.state == state; });
        if (!ok) std::fprintf(stderr, "wanted %s, shows %s in state %d after %s\n", id.c_str(), box->title.c_str(), int(box->audio.state), player->played().c_str());
        return ok;
    }
    uint64_t skipped(std::string *name = nullptr) { std::lock_guard<std::mutex> l(box->mutex); if (name) *name = box->skipped_title; return box->skipped; }
    size_t reported(const std::string &what) { std::lock_guard<std::mutex> l(log->m); size_t n = 0; for (const auto &s : log->seen) n += s == what; return n; }
    size_t recent() { std::lock_guard<std::mutex> l(box->mutex); return box->recent_contexts.size(); }
};

void kinds()
{
    using F = app::AudioFailure;
    app::AudioStatus s;
    assert(app::audio_failure(s) == F::none);
    auto kind = [](AudioError code, int http = 0, int curl = 0) {
        app::AudioStatus s; s.state = AudioState::error; s.error_code = code; s.http_status = http; s.curl_result = curl;
        assert(app::song_failure(s) == (app::audio_failure(s) == F::unplayable || app::audio_failure(s) == F::missing));
        assert(*app::audio_failure_key(s));
        return app::audio_failure(s);
    };
    assert(kind(AudioError::demux) == F::unplayable && kind(AudioError::decode) == F::unplayable);
    assert(kind(AudioError::missing, 200) == F::missing && kind(AudioError::transport, 404, 23) == F::missing);
    for (int http : {302, 400, 429, 500, 502, 503}) assert(kind(AudioError::transport, http, 23) == F::server);
    for (int curl : {0, 6, 7, 18, 28, 56}) assert(kind(AudioError::transport, 0, curl) == F::network);
    assert(kind(AudioError::transport, 206, 18) == F::network && kind(AudioError::transport, 200, 56) == F::network);
    assert(kind(AudioError::transport, 0, 60) == F::tls && kind(AudioError::transport, 0, 77) == F::tls);
    assert(kind(AudioError::auth, 401) == F::auth && kind(AudioError::server, 200) == F::server);
    assert(kind(AudioError::output) == F::output && kind(AudioError::none) == F::unknown);

    for (const char *type : {"application/json", "application/json; charset=utf-8", "Text/HTML;charset=utf-8", "application/xml", "text/xml"})
        assert(app::document_type(type));
    for (const char *type : {"", "audio/mpeg", "audio/flac", "application/octet-stream", "application/ogg", "video/mp4", "text/plain"})
        assert(!app::document_type(type));
    auto json = [](const char *error) { return app::document_error(std::string(R"({"subsonic-response":{"status":"failed","version":"1.16.1","error":)") + error + "}}"); };
    assert(json(R"({"code":70,"message":"data not found"})") == AudioError::missing);
    assert(json(R"({"code":0,"message":"Internal Server Error"})") == AudioError::missing);
    assert(json(R"({ "message":"x", "code" : 40 })") == AudioError::auth && json(R"({"code":44})") == AudioError::auth);
    assert(json(R"({"code":50})") == AudioError::auth && json(R"({"code":60})") == AudioError::server);
    assert(json(R"({"message":"x"})") == AudioError::server && json(R"({"code":)") == AudioError::server);
    assert(app::document_error(R"(<subsonic-response status="failed"><error code="70" message="x"/></subsonic-response>)") == AudioError::missing);
    assert(app::document_error(R"(<subsonic-response status="failed"><error code="40"/></subsonic-response>)") == AudioError::auth);
    assert(app::document_error("<html>Sign in</html>") == AudioError::server && app::document_error("") == AudioError::server);
}

void worker()
{
    using C = app::smoke::Command;
    { // The prefetched successor fails: untouched until its turn, then skipped.
      Session w("a,bad,z"); w.play("a"); assert(w.shows("a"));
      w.player->hear(0.4); assert(eventually([&] { return w.reported("p:a") == 1; }));
      assert(w.player->started() == 1 && !w.skipped());
      w.player->advance(); assert(w.shows("z"));
      std::string name; assert(w.skipped(&name) == 1 && name == "BAD");
      assert(w.player->played() == "a z ");
      w.player->hear(0.4); assert(eventually([&] { return w.reported("p:z") == 1; }));
      assert(w.reported("n:z") == 1 && !w.reported("n:bad") && !w.reported("p:bad") && w.reported("p:a") == 1);
      // Previous still reaches the skipped song by hand; it is skipped again.
      w.command(C::Previous); assert(eventually([&] { return w.skipped() == 2; }));
      assert(w.shows("z") && w.player->played() == "a z bad z ");
      // Pressed again before that, it goes past it.
      w.player->hold_open = true;
      w.command(C::Previous); assert(w.shows("bad", AudioState::opening));
      w.command(C::Previous); assert(w.shows("a", AudioState::opening));
      w.player->release(); assert(w.shows("a") && w.skipped() == 2); }
    { // The first song of an album fails: the album still counts as played.
      Session w("bad,gone,lost,z"); w.play("bad"); assert(w.shows("z"));
      assert(w.skipped() == 3 && eventually([&] { return w.recent() == 1; })); }
    { // The last song fails: it stays, with its error, and nothing starts again.
      Session w("a,bad"); w.play("a"); assert(w.shows("a"));
      w.player->hear(0.1); w.player->advance(); assert(w.shows("bad", AudioState::error));
      rest(300); assert(w.player->started() == 1 && !w.skipped()); }
    { // Only a bad song: no album in the history.
      Session w("bad"); w.play("bad"); assert(w.shows("bad", AudioState::error)); rest(150); assert(!w.recent()); }
    { // Five in a row, then it stops with the error. Next goes on, with a new count.
      Session w("bad1,bad2,bad3,bad4,bad5,bad6,bad7,z"); w.play("bad1");
      assert(w.shows("bad6", AudioState::error)); rest(300);
      assert(w.player->started() == 6 && w.skipped() == 5);
      w.command(C::Next); assert(w.shows("z") && w.skipped() == 6); }
    { // A song that plays for a while ends the count.
      Session w("bad1,bad2,bad3,a,bad4,bad5,bad6,z"); w.play("bad1"); assert(w.shows("a") && w.skipped() == 3);
      { std::lock_guard<std::mutex> l(w.player->m); w.player->s.position = 6; }
      rest(250); w.player->advance(); assert(w.shows("z") && w.skipped() == 6); }
    // Everything that is not about the song stops, as the first song and as a later one.
    for (const char *id : {"net", "e500", "auth", "page", "out"}) {
        Session w(std::string("a,") + id + ",z");
        w.play(id, 1); assert(w.shows(id, AudioState::error)); rest(250);
        assert(w.player->started() == 1 && !w.skipped());
        w.play("a"); assert(w.shows("a")); w.player->hear(0.1); w.player->advance();
        assert(w.shows(id, AudioState::error)); rest(250);
        assert(w.player->started() == 2 && !w.skipped());
    }
    { // Paused while the bad song was opening: the next one waits too.
      Session w("bad,z"); w.player->hold_open = true; w.play("bad"); assert(w.shows("bad", AudioState::opening));
      w.command(C::Pause); assert(w.shows("bad", AudioState::paused));
      w.player->release(); assert(w.shows("z", AudioState::paused));
      w.command(C::Resume); assert(w.shows("z")); }
    { // A waiting Play Next comes right after the skipped song.
      Session w("bad,z"); w.player->hold_open = true; w.play("bad"); assert(w.shows("bad", AudioState::opening));
      { // Pushed directly: the fake cannot prefetch, so the edit may still wait or not.
        std::lock_guard<std::mutex> l(w.box->mutex);
        app::smoke::Command c; c.kind = C::Enqueue; c.item = {ui::music::Kind::Track, "extra", "EXTRA", {}, {}, 0};
        c.generation = w.box->generation; c.playback_revision = w.box->playback_revision;
        w.box->commands.push_back(std::move(c)); w.box->wake.notify_one(); }
      rest(20); w.player->release(); assert(w.shows("extra"));
      w.player->hear(0.1); w.player->advance(); assert(w.shows("z")); }
    { // Shuffle on: the skip follows the shuffled order and keeps it.
      Session w("bad,b,c,d,e,f"); w.player->hold_open = true; w.play("bad"); assert(w.shows("bad", AudioState::opening));
      w.command(C::ShuffleToggle); // Off to off: harmless. Then on.
      { app::smoke::Command c; c.kind = C::ShuffleToggle; c.shuffle_enabled = true; w.command(std::move(c)); }
      assert(eventually([&] { std::lock_guard<std::mutex> l(w.box->mutex); return w.box->shuffle_enabled; }));
      std::string next; { std::lock_guard<std::mutex> l(w.box->mutex); next = w.box->next_title; }
      w.player->release();
      assert(eventually([&] { std::lock_guard<std::mutex> l(w.box->mutex); return w.box->audio.state == AudioState::playing && w.box->title == next && w.box->shuffle_enabled; })); }
    { // Breaks off after half of it was heard: that is a play, once, and the next song follows.
      Session w("a,z"); w.play("a"); assert(w.shows("a"));
      w.player->hear(0.4); assert(eventually([&] { return w.reported("p:a") == 1; }));
      w.player->break_now(); assert(w.shows("z")); rest(150);
      assert(w.reported("p:a") == 1 && w.reported("n:a") == 1 && w.skipped() == 1); }
}
} // namespace

int main()
{
    kinds();
    worker();
    std::puts("PASS: failure kinds; skipping of unplayable songs only, bounded, with queue, pause, shuffle, history and play reports intact");
}
