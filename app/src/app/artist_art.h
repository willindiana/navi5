/* Navi5 — artist artwork worker: server portraits and fanart.tv backdrops.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#pragma once
#include "app/smoke_session.h"

namespace app::smoke {
// Runs until Mailbox::quit, on its own thread (start_worker). One request at a time,
// in order: current artist, next artist in the queue, artist of the last opened page.
void artist_art_worker(const std::shared_ptr<Mailbox> &box, const subsonic::HttpSend &fanart_send,
                       std::chrono::milliseconds retry_first, const std::string &store_path);
} // namespace app::smoke
