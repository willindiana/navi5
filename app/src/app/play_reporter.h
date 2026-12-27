/* Navi5 — sends "now playing" and plays to the server, off the playback worker.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#pragma once
#include "subsonic/subsonic.h"
#include <chrono>
#include <functional>
#include <memory>
#include <string>

namespace app {

struct ReportTiming {
    // Wait after a refused connection; doubles up to retry_max.
    std::chrono::milliseconds retry_first{5000}, retry_max{300000};
    // A play still unsent after this long, or after `attempts`, is dropped.
    std::chrono::milliseconds give_up{3600000};
    int attempts = 8;
    // Sent this long after it was earned, a play carries its start time.
    std::chrono::milliseconds late{10000};
    // Unix time in ms; empty uses the system clock.
    std::function<long long()> wall_ms;
};

/* Calls return at once and never wait for the network. In memory only; failures
 * are silent. The server adds a play for every submission it receives, so one
 * that may have arrived (a timeout, say) is never sent again: only a failure to
 * resolve or connect is retried. */
class PlayReporter {
public:
    // The account a report belongs to; it is only ever sent through this client.
    using Account = std::shared_ptr<const subsonic::Client>;
    static constexpr size_t max_waiting = 32;

    // `send` must make one attempt per call. Without it, or without a thread for
    // it, every call does nothing.
    explicit PlayReporter(subsonic::HttpSend send, ReportTiming timing = {});
    ~PlayReporter(); // Drops what waits; never joins a request in flight.
    PlayReporter(const PlayReporter &) = delete;
    PlayReporter &operator=(const PlayReporter &) = delete;

    void now_playing(Account account, std::string song_id); // Replaces an unsent one.
    void played(Account account, std::string song_id, std::chrono::milliseconds age); // age: since it began.
    void clear(); // Logout or account switch: drops everything unsent.

private:
    struct Shared;
    std::shared_ptr<Shared> shared_;
};

} // namespace app
