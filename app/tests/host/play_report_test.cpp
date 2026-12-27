/* Navi5 — play reporting checks: when a listen counts, what is sent, and how the
 * playback worker feeds both. Fakes only: no server, decoder or console.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "app/play_reporter.h"
#include "app/play_tracker.h"
#include "app/smoke_session.h"
#include <atomic>
#include <cassert>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <mutex>
#include <thread>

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

// Simulated time, polled every 100 ms like the worker does.
struct Listener {
    app::PlayTracker tracker;
    app::AudioStatus status;
    double now = 1000, metadata = 0;
    uint64_t occurrence = 0;
    int announced = 0, played = 0;
    double age = 0;
    explicit Listener(double duration, double song_duration = 0) : metadata(song_duration)
    {
        tracker.start(now);
        status.state = AudioState::playing; status.duration = duration;
    }
    void look()
    {
        const auto report = tracker.observe(now, status, occurrence, metadata);
        announced += report.now_playing; played += report.played;
        if (report.played) age = report.age;
    }
    void listen(double seconds)
    {
        for (int i = 0, n = int(std::lround(seconds * 10)); i < n; ++i) {
            now += 0.1; status.position += 0.1; look();
        }
    }
    void wait(double seconds) { for (int i = 0, n = int(std::lround(seconds * 10)); i < n; ++i) { now += 0.1; look(); } }
    // One poll sees it in progress, playback still at the old position.
    void seek(double target)
    {
        status.seeking = true; now += 0.1; look();
        status.seeking = false; status.position = target; now += 0.1; look();
    }
};

void tracker_thresholds()
{
    { Listener l(200); l.listen(99.8); assert(!l.played); l.listen(0.3); assert(l.played == 1); // Half.
      assert(std::fabs(l.age - 100) < 0.3); l.listen(99); assert(l.played == 1 && l.announced == 1); }
    { Listener l(3600); l.listen(239.8); assert(!l.played); l.listen(0.3); assert(l.played == 1); } // Four minutes.
    { Listener l(0, 100); l.listen(49.8); assert(!l.played); l.listen(0.3); assert(l.played == 1); } // Metadata duration.
    { Listener l(60, 1000); l.listen(30.1); assert(l.played == 1); } // The stream's own duration wins.
    { Listener l(NAN, 0); l.listen(239.8); assert(!l.played); l.listen(0.3); assert(l.played == 1); } // Neither.
    { Listener l(200); l.listen(99); l.status.state = AudioState::error; l.wait(200); assert(!l.played); }
    { Listener l(200); l.listen(99); l.status = {}; l.wait(200); assert(!l.played); } // Stopped.
    { Listener l(0); l.status.state = AudioState::opening; l.wait(500); assert(!l.played && !l.announced);
      l.status.state = AudioState::playing; l.status.duration = 10; l.wait(500); // Ready, nothing out yet.
      assert(!l.played && !l.announced);
      l.status.buffering = true; l.status.position = 0.04; l.now += 0.1; l.look(); assert(!l.announced);
      l.status.buffering = false; l.listen(0.1); assert(l.announced == 1);
      l.listen(5); assert(l.played == 1 && l.announced == 1); }
}

void tracker_pause_and_seek()
{
    { Listener l(200); l.listen(60); l.status.state = AudioState::paused; l.wait(500); assert(!l.played);
      l.status.state = AudioState::playing; l.status.buffering = true; l.wait(500); assert(!l.played);
      l.status.buffering = false; l.listen(39.8); assert(!l.played); l.listen(0.4);
      assert(l.played == 1 && l.announced == 1); }
    { Listener l(200); l.listen(5); l.seek(195); l.listen(4.9); assert(!l.played); // To the end.
      l.status.state = AudioState::ended; l.now += 0.1; l.look(); assert(!l.played); }
    { Listener l(200); l.listen(5); l.seek(150); l.listen(40); l.seek(20); l.listen(54.5); assert(!l.played);
      l.listen(1); assert(l.played == 1); } // What was heard adds up wherever it was.
    { Listener l(200); // 96 s of jumping about, far or just a little: never more than 96 s heard.
      for (int i = 0; i < 240; ++i) { l.seek(i % 2 ? 180 : 10); l.seek(l.status.position + 0.4); }
      assert(l.now < 1097 && !l.played); }
    { Listener l(200); for (int i = 0; i < 90; ++i) { l.status.position += 0.45; l.now += 0.1; l.look(); } assert(!l.played); }
    { Listener l(200); l.listen(150); assert(l.played == 1); // Scrubbing back is the same listen.
      l.seek(0); l.listen(199); assert(l.played == 1 && l.announced == 1); }
}

void tracker_restart()
{
    { Listener l(200); l.listen(120); assert(l.played == 1); // Previous: a new play once back at 0.
      l.tracker.restart(); l.seek(0); l.listen(99.5); assert(l.played == 1 && l.announced == 2);
      l.listen(1); assert(l.played == 2); }
    { Listener l(200); l.listen(60); l.tracker.restart(); l.seek(0); l.listen(60); assert(!l.played); } // Not summed.
    { Listener l(200); l.listen(120); l.tracker.restart(); // Failed seek: the same listen goes on.
      l.status.seeking = true; l.wait(0.5); l.status.seeking = false; l.status.seek_failed = true;
      l.listen(79); assert(l.played == 1 && l.announced == 1); }
}

void tracker_transitions()
{
    { // Repeat, or the same song twice: each occurrence earns its own.
      Listener l(100);
      for (int i = 0; i < 3; ++i) {
          l.listen(99.9);
          l.now += 0.1; l.status.position = 0.05; ++l.status.track; l.look(); // Old one first.
          ++l.occurrence; l.look();
          assert(l.played == i + 1 && l.announced == i + 2);
      } }
    { // A new session at occurrence 0 is a new play too.
      Listener l(100); l.listen(60); l.tracker.start(l.now); l.status.position = 0; l.listen(60);
      assert(l.played == 2 && l.announced == 2); }
    { // The end was reached between two looks: the missing stretch counts...
      Listener l(1); l.listen(0.4); assert(!l.played);
      l.now += 0.7; l.status.track = 1; l.status.position = 0.1; l.look(); assert(l.played == 1); }
    { // ...but a jump to the end does not.
      Listener l(100); l.listen(20); l.now += 0.1; l.status.track = 1; l.status.position = 0.02; l.look();
      ++l.occurrence; l.look(); assert(!l.played); }
    { // Three transitions in one late poll: every song gets its own time.
      Listener l(1, 1); l.listen(0.2);
      l.now += 3; l.status.track = 3; l.status.position = 0.1;
      l.look(); assert(l.played == 1);
      for (int i = 1; i < 3; ++i) { ++l.occurrence; l.look(); assert(l.played == i + 1 && l.announced == 1); }
      ++l.occurrence; l.look(); assert(l.played == 3 && l.announced == 2); }
    { // Songs that ended at once (broken files) were not heard.
      Listener l(100, 100); l.listen(10);
      l.now += 0.1; l.status.track = 3; l.status.position = 0.05;
      for (; l.occurrence < 3; ++l.occurrence) l.look();
      l.look(); assert(!l.played && l.announced == 2); }
    { // The successor failed before any audio.
      Listener l(100, 1); l.listen(20); l.status.state = AudioState::error; l.status.error_track = 1; l.now += 5;
      l.look(); ++l.occurrence; l.look(); assert(!l.played && l.announced == 1); }
}

// What reached the "server", with a scripted answer per request.
struct Server {
    struct Seen { std::string url; bool submission; };
    std::mutex m; std::condition_variable cv;
    std::vector<Seen> seen;
    std::vector<subsonic::LoginFailure> failures; // For the next submissions; then success.
    std::string body = R"({"subsonic-response":{"status":"ok"}})";
    int status = 200;
    bool hold = false, hold_announcements = false;
    subsonic::HttpSend send()
    {
        return [this](const std::string &method, const std::string &url, const std::vector<std::string> &, const std::string &) {
            assert(method == "GET" && url.find("/rest/scrobble?") != std::string::npos);
            std::unique_lock<std::mutex> l(m);
            const bool submission = url.find("submission=true") != std::string::npos;
            seen.push_back({url, submission}); cv.notify_all();
            cv.wait(l, [&] { return submission ? !hold : !hold_announcements; });
            if (submission && !failures.empty()) {
                const auto failure = failures.front(); failures.erase(failures.begin());
                return subsonic::HttpResponse{0, {}, "x", failure};
            }
            return subsonic::HttpResponse{status, body, {}};
        };
    }
    void release() { std::lock_guard<std::mutex> l(m); hold = hold_announcements = false; cv.notify_all(); }
    size_t plays(const std::string &part = "")
    {
        std::lock_guard<std::mutex> l(m); size_t n = 0;
        for (const auto &s : seen) n += s.submission && s.url.find(part) != std::string::npos;
        return n;
    }
    size_t announcements(const std::string &part = "")
    {
        std::lock_guard<std::mutex> l(m); size_t n = 0;
        for (const auto &s : seen) n += !s.submission && s.url.find(part) != std::string::npos;
        return n;
    }
    std::string last() { std::lock_guard<std::mutex> l(m); return seen.back().url; }
};

app::PlayReporter::Account account(const char *name)
{
    return std::make_shared<const subsonic::Client>("https://example.invalid", name, "fixture",
        [](const std::string &) -> subsonic::HttpResponse { assert(false); return {}; }); // Never the retrying transport.
}
long long time_of(const std::string &url)
{
    const auto at = url.find("&time=");
    return at == std::string::npos ? 0 : std::stoll(url.substr(at + 6));
}

void reporter()
{
    using F = subsonic::LoginFailure;
    constexpr long long wall = 1900000000000;
    app::ReportTiming quick;
    quick.retry_first = milliseconds(20); quick.retry_max = milliseconds(40); quick.attempts = 4;
    quick.wall_ms = [] { return wall; };
    const auto me = account("me");
    // Server objects outlive their reporter's thread: static, one per case.
    { // Live: one request each, no time.
      static Server s; app::PlayReporter r(s.send(), quick);
      r.now_playing(me, "a"); assert(eventually([&] { return s.announcements("id=a") == 1; }));
      r.played(me, "a", milliseconds(5000)); assert(eventually([&] { return s.plays("id=a") == 1; }));
      rest(100); assert(s.seen.size() == 2 && !time_of(s.last())); }
    // Whatever may have arrived is never sent again.
    for (F failure : {F::Timeout, F::Transport, F::Tls, F::Untrusted, F::Redirect, F::Initialization}) {
        static std::vector<std::unique_ptr<Server>> servers;
        servers.push_back(std::make_unique<Server>()); Server &s = *servers.back(); s.failures = {failure};
        app::PlayReporter r(s.send(), quick);
        r.played(me, "a", milliseconds(0)); assert(eventually([&] { return s.plays() == 1; }));
        rest(150); assert(s.plays() == 1);
        r.played(me, "b", milliseconds(0)); assert(eventually([&] { return s.plays("id=b") == 1; })); // Next one still goes.
    }
    for (int status : {401, 403, 500, 200}) { // 200: Subsonic error 40, refused credentials.
        static std::vector<std::unique_ptr<Server>> servers;
        servers.push_back(std::make_unique<Server>()); Server &s = *servers.back(); s.status = status;
        s.body = R"({"subsonic-response":{"status":"failed","error":{"code":40,"message":"x"}}})";
        app::PlayReporter r(s.send(), quick);
        r.played(me, "a", milliseconds(0)); assert(eventually([&] { return s.plays() == 1; }));
        rest(100); assert(s.plays() == 1);
    }
    { // Never connected: tried again, in order, with the original start time.
      static Server s; s.failures = {F::Connection, F::Connection};
      app::PlayReporter r(s.send(), quick);
      r.played(me, "a", milliseconds(60000)); r.played(me, "b", milliseconds(0));
      assert(eventually([&] { return s.plays("id=b") == 1; }));
      assert(s.plays("id=a") == 3);
      std::lock_guard<std::mutex> l(s.m);
      assert(!time_of(s.seen[0].url));
      for (int i : {1, 2}) { const auto t = time_of(s.seen[i].url); assert(t <= wall - 60000 && t > wall - 70000); } }
    { // Bounded attempts.
      static Server s; s.failures.assign(20, F::Connection);
      app::PlayReporter r(s.send(), quick);
      r.played(me, "a", milliseconds(0)); assert(eventually([&] { return s.plays() == 4; }));
      rest(150); assert(s.plays() == 4); }
    { // Bounded age.
      static Server s; s.failures.assign(20, F::Connection);
      auto t = quick; t.give_up = milliseconds(100); t.retry_first = t.retry_max = milliseconds(200);
      app::PlayReporter r(s.send(), t);
      r.played(me, "a", milliseconds(0)); rest(400); assert(s.plays() == 1); }
    { // A clock that cannot be right stays out of it.
      static Server s; s.failures = {F::Connection};
      auto t = quick; t.wall_ms = [] { return 1000LL; };
      app::PlayReporter r(s.send(), t);
      r.played(me, "a", milliseconds(0)); assert(eventually([&] { return s.plays() == 2; }));
      assert(!time_of(s.last())); }
    { // Behind a slow request a play is late: it carries its start time. "Now
      // playing" is replaced meanwhile, and the play goes first.
      static Server s; s.hold_announcements = true;
      auto t = quick; t.late = milliseconds(50);
      app::PlayReporter r(s.send(), t);
      r.now_playing(me, "a"); assert(eventually([&] { return s.announcements() == 1; }));
      r.now_playing(me, "b"); r.now_playing(me, "c"); r.played(me, "a", milliseconds(3000));
      rest(100); s.release();
      assert(eventually([&] { return s.announcements("id=c") == 1; }));
      std::lock_guard<std::mutex> l(s.m);
      assert(s.seen.size() == 3 && s.seen[1].submission && time_of(s.seen[1].url) <= wall - 3000); }
    { // Failed "now playing" is not repeated.
      static Server s; s.status = 500; app::PlayReporter r(s.send(), quick);
      r.now_playing(me, "a"); rest(150); assert(s.announcements() == 1); }
    { // clear() drops what waits, and what is in flight is not tried again.
      static Server s; s.hold = true; s.failures = {F::Connection};
      app::PlayReporter r(s.send(), quick);
      r.played(me, "a", milliseconds(0)); assert(eventually([&] { return s.plays() == 1; }));
      r.played(me, "b", milliseconds(0)); r.now_playing(me, "b"); r.clear();
      const auto other = account("other"); r.played(other, "c", milliseconds(0));
      s.release();
      assert(eventually([&] { return s.plays("u=other") == 1; })); rest(100);
      assert(s.seen.size() == 2 && s.plays("id=c") == 1 && s.plays("u=me") == 1); }
    { // Bounded queue: the oldest gives way.
      static Server s; s.hold = true; app::PlayReporter r(s.send(), quick);
      r.played(me, "first", milliseconds(0)); assert(eventually([&] { return s.plays() == 1; }));
      for (size_t i = 0; i <= app::PlayReporter::max_waiting; ++i) r.played(me, "n" + std::to_string(i) + "n", milliseconds(0));
      s.release();
      assert(eventually([&] { return s.plays("id=n32n") == 1; }));
      assert(s.plays() == 1 + app::PlayReporter::max_waiting && !s.plays("id=n0n")); }
    { app::PlayReporter r({}); r.now_playing(me, "a"); r.played(me, "a", milliseconds(0)); r.clear(); } // Off.
}

struct FakePlayer : app::AudioPlayer {
    std::mutex m;
    app::AudioStatus s;
    std::string next; bool known = false;
    std::vector<std::string> declared;
    int starts = 0, pauses = 0;
    std::shared_ptr<std::atomic<bool>> flag = std::make_shared<std::atomic<bool>>(false);
    bool start(std::string, std::string url) override
    {
        std::lock_guard<std::mutex> l(m); ++starts; s = {}; s.state = AudioState::playing; s.duration = 0.6;
        next = std::move(url); known = true; return true;
    }
    bool queue_next(std::string url, uint64_t track) override
    {
        std::lock_guard<std::mutex> l(m); if (known || track != s.next_track) return false;
        next = url; known = true; declared.push_back(std::move(url)); return true;
    }
    void stop() override { std::lock_guard<std::mutex> l(m); s = {}; }
    void pause() override { std::lock_guard<std::mutex> l(m); ++pauses; s.state = AudioState::paused; }
    void resume() override { std::lock_guard<std::mutex> l(m); s.state = AudioState::playing; }
    bool seek(double to, uint64_t) override { std::lock_guard<std::mutex> l(m); s.position = to; return true; }
    app::AudioStatus status() const override
    {
        auto &self = const_cast<FakePlayer &>(*this); std::lock_guard<std::mutex> l(self.m); return s;
    }
    std::shared_ptr<std::atomic<bool>> cancel_flag() override { return flag; }
    // Real time must have passed for progress to be believed.
    void hear(double seconds) { rest(int(seconds * 1000) + 50); std::lock_guard<std::mutex> l(m); s.position += seconds; }
    void advance() { std::lock_guard<std::mutex> l(m); assert(known && !next.empty()); ++s.track; s.next_track = s.track; s.position = 0; known = false; }
};

struct Session {
    std::shared_ptr<app::smoke::Mailbox> box = std::make_shared<app::smoke::Mailbox>();
    std::shared_ptr<FakePlayer> player = std::make_shared<FakePlayer>();
    explicit Session(Server &server)
    {
        const bool started = app::smoke::start_worker(box, [](const std::string &url) {
            assert(url.find("scrobble") == std::string::npos); // Never the retrying transport.
            std::string body;
            if (url.find("getAlbum?") != std::string::npos)
                body = R"(,"album":{"id":"al","song":[{"id":"a","title":"A"},{"id":"dup","title":"D1"},{"id":"dup","title":"D2"},{"id":"z","title":"Z"}]})";
            return subsonic::HttpResponse{200, "{\"subsonic-response\":{\"status\":\"ok\"" + body + "}}", {}};
        }, player, server.send());
        assert(started);
    }
    ~Session()
    {
        { std::lock_guard<std::mutex> l(box->mutex); box->quit = true; box->wake.notify_all(); box->browse_wake.notify_all(); }
        rest(150);
    }
    void command(app::smoke::Command c) { c.generation = box->generation; c.playback_revision = box->playback_revision; const bool sent = box->send(std::move(c)); assert(sent); }
    void command(app::smoke::Command::Kind kind) { app::smoke::Command c; c.kind = kind; command(std::move(c)); }
    void login(const char *user)
    {
        box->reset();
        app::smoke::Command c; c.kind = app::smoke::Command::Login; c.server = "https://example.invalid";
        c.username = user; c.password = "fixture"; command(std::move(c));
        assert(eventually([&] { std::lock_guard<std::mutex> l(box->mutex); return !box->results.empty() && box->results.back().ok; }));
    }
    void play()
    {
        app::smoke::Command c; c.kind = app::smoke::Command::Play; c.play.context_id = "al"; c.play.song_id = "a";
        command(std::move(c)); assert(shows("A"));
    }
    bool shows(const char *title) { return eventually([&] { std::lock_guard<std::mutex> l(box->mutex); return box->title == title; }); }
};

void worker()
{
    using C = app::smoke::Command;
    { // Whole queue: one play per occurrence, also for the song that is in it twice.
      static Server s; Session w(s); w.login("me"); w.play();
      rest(250); assert(s.seen.empty()); // Admitted and prefetched, not heard.
      w.player->hear(0.2); assert(eventually([&] { return s.announcements("id=a") == 1; })); assert(!s.plays());
      w.player->hear(0.2); assert(eventually([&] { return s.plays("id=a") == 1; }));
      assert(!s.announcements("id=dup") && !s.plays("id=dup"));
      w.player->advance(); assert(w.shows("D1"));
      w.player->hear(0.4); assert(eventually([&] { return s.plays("id=dup") == 1; }));
      w.player->advance(); assert(w.shows("D2"));
      w.player->hear(0.4); assert(eventually([&] { return s.plays("id=dup") == 2; }));
      w.player->advance(); assert(w.shows("Z"));
      w.command(C::Next); rest(200); assert(w.player->starts == 1); // Nowhere to go: same play goes on.
      w.player->hear(0.4); assert(eventually([&] { return s.plays("id=z") == 1; }));
      w.command(C::Next); w.player->hear(0.2); rest(250);
      assert(s.plays("id=z") == 1 && s.plays() == 4);
      assert(s.announcements("id=dup") == 2 && s.announcements("id=z") == 1); }
    { // Skipped early: no play. Previous on the first song: played again from 0.
      static Server s; Session w(s); w.login("me"); w.play();
      w.player->hear(0.2); w.command(C::Next); assert(w.shows("D1"));
      w.player->hear(0.1); w.command(C::Previous); assert(w.shows("A") && !s.plays());
      w.player->hear(0.4); assert(eventually([&] { return s.plays("id=a") == 1; }));
      w.command(C::Previous); assert(eventually([&] { return w.player->status().position == 0; }));
      rest(150); w.player->hear(0.4); assert(eventually([&] { return s.plays("id=a") == 2; }));
      assert(s.plays() == 2); }
    { // A stalled report holds up neither the next gapless declaration nor controls;
      // timing out, it is not repeated.
      static Server s; s.hold = true; s.failures = {subsonic::LoginFailure::Timeout};
      Session w(s); w.login("me"); w.play();
      w.player->hear(0.4); assert(eventually([&] { return s.plays() == 1; }));
      const auto before = std::chrono::steady_clock::now();
      w.player->advance();
      assert(eventually([&] { std::lock_guard<std::mutex> l(w.player->m); return w.player->declared.size() == 1; }));
      w.command(C::Pause); assert(eventually([&] { std::lock_guard<std::mutex> l(w.player->m); return w.player->pauses == 1; }));
      assert(std::chrono::steady_clock::now() - before < std::chrono::seconds(2) && s.plays() == 1);
      s.release(); rest(200); assert(s.plays() == 1); }
    { // Logout and another account: nothing of the first is left to send.
      static Server s; s.hold = true; Session w(s); w.login("first"); w.play();
      w.player->hear(0.4); assert(eventually([&] { return s.plays("u=first") == 1; }));
      w.player->advance(); assert(w.shows("D1")); w.player->hear(0.4); rest(250); // Waits in the queue.
      w.login("second"); w.play(); s.release();
      w.player->hear(0.4); assert(eventually([&] { return s.plays("u=second") == 1; }));
      rest(100); assert(s.plays("u=first") == 1 && !s.plays("id=dup") && s.plays() == 2); }
}
} // namespace

int main()
{
    tracker_thresholds();
    tracker_pause_and_seek();
    tracker_restart();
    tracker_transitions();
    reporter();
    worker();
    std::puts("PASS: play tracking, reporting and the worker between them");
}
