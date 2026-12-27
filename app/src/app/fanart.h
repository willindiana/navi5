/* Navi5 — optional Fanart.tv widescreen artist artwork.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#pragma once

#include "subsonic/subsonic.h"
#include <chrono>

namespace app::fanart {

/* Empty in builds without the generated project-key header. The project key
 * identifies the app to fanart.tv and is public by design: it is a plain string
 * in every release binary and in the relink archive (docs/CI_RELEASE.md). */
const char *project_key();
/* True when this build carries a usable project key (lookups can happen). */
bool available();

/* Per-request limit. Slow mobile links stall for 5-8 s now and then. */
constexpr int request_timeout_s = 10;

/* Wait after a failed lookup: doubles from the first to the most (16 minutes)
 * while failures continue. After a rate limit or a rejected key it is at least
 * 60 s. Factors of the first wait, so tests scale all three together. */
constexpr std::chrono::milliseconds retry_first = std::chrono::seconds(5);
constexpr int retry_refused_factor = 12, retry_max_factor = 192;

/* A canonical MusicBrainz ID (36-character UUID). */
bool valid_mbid(const std::string &id);
/* The HTTPS form of a fanart.tv image URL; empty for any other URL. */
std::string asset_url(std::string url);

/* Found and None are final answers and may be cached; Retry (transport error,
 * timeout, unreadable reply, 401/403, 429, 5xx) means "try again after a back-off". */
enum class Outcome { Found, None, Retry };
struct Lookup {
    Outcome outcome = Outcome::None;
    std::string url;   /* validated HTTPS 16:9 artistbackground URL when Found */
    bool refused = false;   /* Retry only: rate limit or rejected key (401/403/429) */
};

/* One blocking metadata request, for the artwork worker only. The project key
 * travels in the api-key header; an optional user-supplied personal key
 * (fanart.tv terms) rides along as client-key. Neither ever appears in the URL
 * or logs. */
Lookup artist_background(const std::string &music_brainz_id, const std::string &key,
                         const std::string &personal_key, const subsonic::HttpSend &send);

} // namespace app::fanart
