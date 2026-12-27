/* Navi5 — sends "now playing" and plays to the server, off the playback worker.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "app/play_reporter.h"
#include "app/spawn.h"
#include "jf/curl_diag.h"
#include <algorithm>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <optional>
#include <utility>

namespace app {
namespace {
using Clock = std::chrono::steady_clock;
using std::chrono::milliseconds;

// A console without network time can be years off. A start time outside
// 2026..2050 is left out rather than filed under a wrong date.
constexpr long long wall_min = 1767225600000, wall_max = 2524608000000;

struct Item {
    PlayReporter::Account account;
    std::string song_id;
    Clock::time_point queued, started;
    int attempts = 0;
};
} // namespace

struct PlayReporter::Shared {
    std::mutex mutex;
    std::condition_variable wake;
    bool quit = false;
    uint64_t cleared = 0;
    std::deque<Item> plays;
    std::optional<Item> current; // "Now playing": the newest only.
    subsonic::HttpGet once;
    ReportTiming timing;

    subsonic::LoginFailure send(const Item &item, bool submission, long long time_ms) const
    {
        std::string error; // Dropped: nothing about a request is ever shown or logged.
        subsonic::LoginFailure failure = subsonic::LoginFailure::None;
        item.account->scrobble(item.song_id, submission, &error, &failure, time_ms, once);
        return failure;
    }
    long long start_time(const Item &item) const
    {
        const auto now = Clock::now();
        if (!item.attempts && now - item.queued < timing.late) return 0; // Live: the server's clock is best.
        const long long wall = timing.wall_ms ? timing.wall_ms() :
            std::chrono::duration_cast<milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
        const long long began = wall - std::chrono::duration_cast<milliseconds>(now - item.started).count();
        return began >= wall_min && wall <= wall_max ? began : 0;
    }
    void run()
    {
        auto delay = timing.retry_first;
        Clock::time_point retry_at{};
        for (;;) {
            Item item;
            bool submission = false;
            uint64_t before;
            {
                std::unique_lock<std::mutex> lock(mutex);
                for (;;) {
                    if (quit) return;
                    const auto now = Clock::now();
                    while (!plays.empty() && now - plays.front().queued >= timing.give_up) plays.pop_front();
                    // Plays first: "now playing" may be lost, a play should not be.
                    if (!plays.empty() && now >= retry_at) {
                        item = std::move(plays.front()); plays.pop_front(); submission = true;
                        break;
                    }
                    if (current) {
                        item = std::move(*current); current.reset();
                        if (now - item.queued < std::chrono::seconds(30)) break;
                        continue; // Held up behind a slow play: old news.
                    }
                    if (plays.empty()) wake.wait(lock);
                    else wake.wait_for(lock, retry_at - now);
                }
                before = cleared;
            }
            const auto failure = send(item, submission, submission ? start_time(item) : 0);
            if (!submission) continue; // One try.
            // Connection is could-not-resolve or could-not-connect on a fresh
            // connection, so nothing was sent. Everything else may have arrived.
            if (failure != subsonic::LoginFailure::Connection) {
                delay = timing.retry_first; retry_at = {};
                continue;
            }
            retry_at = Clock::now() + delay;
            delay = std::min(delay * 2, timing.retry_max);
            std::lock_guard<std::mutex> lock(mutex);
            if (++item.attempts < timing.attempts && before == cleared && plays.size() < max_waiting)
                plays.push_front(std::move(item));
        }
    }
};

PlayReporter::PlayReporter(subsonic::HttpSend send, ReportTiming timing)
{
    if (!send) return;
    auto shared = std::make_shared<Shared>();
    shared->once = [send = std::move(send)](const std::string &url) { return send("GET", url, {}, ""); };
    shared->timing = std::move(timing);
    if (jelly5::spawn_media([shared] {
#ifdef NAVI5_DEV_TOOLS
            jf::request_tag = 'S';
#endif
            shared->run();
        })) shared_ = std::move(shared);
}
PlayReporter::~PlayReporter()
{
    if (!shared_) return;
    std::lock_guard<std::mutex> lock(shared_->mutex);
    shared_->quit = true; shared_->plays.clear(); shared_->current.reset();
    shared_->wake.notify_one();
}
void PlayReporter::now_playing(Account account, std::string song_id)
{
    if (!shared_ || !account || song_id.empty()) return;
    const auto now = Clock::now();
    std::lock_guard<std::mutex> lock(shared_->mutex);
    shared_->current = Item{std::move(account), std::move(song_id), now, now};
    shared_->wake.notify_one();
}
void PlayReporter::played(Account account, std::string song_id, milliseconds age)
{
    if (!shared_ || !account || song_id.empty()) return;
    const auto now = Clock::now();
    std::lock_guard<std::mutex> lock(shared_->mutex);
    if (shared_->plays.size() >= max_waiting) shared_->plays.pop_front(); // Oldest gives way.
    shared_->plays.push_back(Item{std::move(account), std::move(song_id), now, now - age});
    shared_->wake.notify_one();
}
void PlayReporter::clear()
{
    if (!shared_) return;
    std::lock_guard<std::mutex> lock(shared_->mutex);
    ++shared_->cleared;
    shared_->plays.clear(); shared_->current.reset();
}

} // namespace app
