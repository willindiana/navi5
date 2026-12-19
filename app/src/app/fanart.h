/* Navi5 — optional Fanart.tv widescreen artist artwork.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#pragma once

#include "subsonic/subsonic.h"

namespace app::fanart {

/* Empty in builds without the generated project-key header. */
const char *project_key();

/* One blocking metadata request, for the metadata worker only. Returns a
 * validated HTTPS 16:9 artistbackground URL, or empty on any failure. The
 * project key travels in the api-key header; an optional user-supplied
 * personal key (fanart.tv terms) rides along as client-key. Neither ever
 * appears in the URL or logs. */
std::string artist_background(const std::string &music_brainz_id, const std::string &key,
                              const std::string &personal_key, const subsonic::HttpSend &send);

} // namespace app::fanart
