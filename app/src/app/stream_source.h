/* Navi5 — which stream of a song is asked for, and what the server may answer instead.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#pragma once
#include "app/audio_player.h"
#include <string>

namespace app {

/* Always the original file: format=raw overrides a bitrate limit or player
 * setting on the server, and is the only form that always has a length and
 * ranges. */
template <class Client> std::string song_stream_url(const Client &client, const std::string &song_id)
{
    return client.stream_url(song_id, "raw");
}

/* Navidrome reports most errors as HTTP 200 with a Subsonic JSON or XML body; a
 * proxy may answer with a web page. Neither is an audio file. */
inline bool document_type(std::string type)
{
    for (char &c : type) if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
    type = type.substr(0, type.find_first_of("; \t"));
    return type == "application/json" || type == "application/xml" || type == "text/xml" ||
        type == "text/html" || type == "application/xhtml+xml";
}

/* What such a body means for this song. Codes: 70 is a song the server no longer
 * knows; 0 is all Navidrome says when the file is gone from its disk. */
inline AudioError document_error(const std::string &body)
{
    if (body.find("subsonic-response") == std::string::npos) return AudioError::server;
    auto at = body.find("\"code\"");
    at = at != std::string::npos ? at + 6 : body.find("code=\"");
    if (at == std::string::npos) return AudioError::server;
    at = body.find_first_of("0123456789", at);
    if (at == std::string::npos) return AudioError::server;
    int code = 0;
    for (; at < body.size() && body[at] >= '0' && body[at] <= '9' && code < 1000; ++at) code = code * 10 + body[at] - '0';
    if ((code >= 40 && code <= 44) || code == 50) return AudioError::auth;
    return code == 0 || code == 70 ? AudioError::missing : AudioError::server;
}

} // namespace app
