/* Navi5 — which stream of a song is asked for.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#pragma once
#include <string>

namespace app {

/* Always the original file: format=raw overrides a bitrate limit or player
 * setting on the server, and is the only form that always has a length and
 * ranges. */
template <class Client> std::string song_stream_url(const Client &client, const std::string &song_id)
{
    return client.stream_url(song_id, "raw");
}

} // namespace app
