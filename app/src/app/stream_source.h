/* Navi5 — which stream of a song is asked for, and what the server may answer instead.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#pragma once
#include "app/audio_player.h"
#include <cstdint>
#include <mutex>
#include <set>
#include <string>

namespace app {

/* Always the original file: format=raw overrides a bitrate limit or player
 * setting on the server, and is the only form that always has a length and
 * ranges. The player itself turns it into the FLAC conversion when it must. */
template <class Client> std::string song_stream_url(const Client &client, const std::string &song_id)
{
    return client.stream_url(song_id, "raw");
}

/* The same song as FLAC made by the server, starting `second` seconds in. Empty
 * for a URL that did not come from song_stream_url. */
inline std::string converted_url(const std::string &url, int64_t second = 0)
{
    static const std::string raw = "&format=raw";
    const auto at = url.find(raw);
    if (at == std::string::npos) return {};
    std::string result = url;
    result.replace(at, raw.size(), "&format=flac");
    if (second > 0) result += "&timeOffset=" + std::to_string(second);
    return result;
}

/* Songs whose original could not be played here, but whose conversion could. In
 * memory only. Keyed by server and song ID; credentials in the URL stay out. */
class ConvertedSongs {
public:
    bool has(const std::string &url)
    {
        std::lock_guard<std::mutex> lock(mutex_);
        return songs_.count(key(url)) != 0;
    }
    void add(const std::string &url)
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (songs_.size() >= 20000) songs_.clear(); // As many as a queue holds.
        songs_.insert(key(url));
    }
private:
    static std::string key(const std::string &url)
    {
        const auto query = url.find('?'), id = url.find("&id=");
        if (query == std::string::npos || id == std::string::npos) return url;
        return url.substr(0, query) + url.substr(id, url.find('&', id + 1) - id);
    }
    std::mutex mutex_;
    std::set<std::string> songs_;
};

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
