/* Navi5 — optional Fanart.tv widescreen artist artwork.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#pragma once

#include "subsonic/subsonic.h"

namespace app::fanart {

/* Empty in builds without the generated project-key header. The project key
 * identifies the app to fanart.tv and is public by design: it is a plain string
 * in every release binary and in the relink archive (docs/CI_RELEASE.md). */
const char *project_key();
/* True when this build carries a usable project key (lookups can happen). */
bool available();

/* A short per-request limit: fanart.tv is optional decoration, and the lookup
 * runs on the metadata worker that also serves browsing. */
constexpr int request_timeout_s = 5;

/* Found and None are final answers and may be cached; Retry (transport error,
 * timeout, 401/403, 429, 5xx) means "try again after a back-off". */
enum class Outcome { Found, None, Retry };
struct Lookup {
    Outcome outcome = Outcome::None;
    std::string url;   /* validated HTTPS 16:9 artistbackground URL when Found */
};

/* One blocking metadata request, for the metadata worker only. The project key
 * travels in the api-key header; an optional user-supplied personal key
 * (fanart.tv terms) rides along as client-key. Neither ever appears in the URL
 * or logs. */
Lookup artist_background(const std::string &music_brainz_id, const std::string &key,
                         const std::string &personal_key, const subsonic::HttpSend &send);

} // namespace app::fanart
