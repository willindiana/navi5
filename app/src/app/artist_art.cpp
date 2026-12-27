/* Navi5 — artist artwork worker: server portraits and fanart.tv backdrops.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "app/artist_art.h"
#include "app/fanart.h"
#include "app/fanart_store.h"
#include <algorithm>
#include <ctime>

namespace app::smoke {
void Mailbox::refresh_art()
{
    const auto images = [&](const std::string &id) {
        const auto found = id.empty() ? artist_images.end() : artist_images.find(id);
        return found == artist_images.end() ? ArtistImages{} : found->second;
    };
    auto shown = images(artist_id);
    portrait_url = std::move(shown.portrait);
    backdrop_url = std::move(shown.backdrop);
    std::vector<std::string> ahead;
    for (const auto *id : {&next_artist_id, &page_artist_id}) {
        auto url = images(*id).backdrop;
        if (!url.empty() && url != backdrop_url && std::find(ahead.begin(), ahead.end(), url) == ahead.end())
            ahead.push_back(std::move(url));
    }
    backdrops_ahead = std::move(ahead);
}
void artist_art_worker(const std::shared_ptr<Mailbox> &box, const subsonic::HttpSend &fanart_send,
                       std::chrono::milliseconds retry_first, const std::string &store_path)
{
    using clock = std::chrono::steady_clock;
    // ponytail: one map for the session; past this size it drops entries nobody waits for.
    constexpr size_t max_known = 2 * fanart::Store::capacity;
    constexpr auto save_interval = std::chrono::seconds(10);
    const auto retry_max = retry_first * fanart::retry_max_factor;
    struct Art {
        std::string portrait, backdrop, music_brainz_id;
        bool fanart_final = false;   // Found/None: not asked again this session.
        bool info_done = false;      // The server answered getArtistInfo2.
        clock::time_point info_retry_at{};
        std::chrono::milliseconds info_wait{};
    };
    const bool fanart_on = fanart::available();
    fanart::Store store(fanart_on ? store_path : std::string{});
    bool dirty = false;
    clock::time_point save_at{};
    std::map<std::string, Art> known;
    uint64_t active = 0;
    std::shared_ptr<const subsonic::Client> account;
    std::string scope, seen_personal_key;
    // After a failed fanart.tv lookup no artist asks again until the back-off ends.
    clock::time_point fanart_retry_at{};
    std::chrono::milliseconds fanart_wait = retry_first;
    bool idle = false;
    for (;;) {
        std::vector<std::string> wanted; // Highest priority first.
        std::string personal_key;
        bool switched = false;
        {
            std::unique_lock<std::mutex> lock(box->mutex);
            if (idle) box->art_wake.wait_for(lock, std::chrono::milliseconds(100), [&] { return box->quit || box->art_poke; });
            if (box->quit) break;
            box->art_poke = false;
            switched = active != box->generation || account != box->browse_client;
            if (switched) {
                active = box->generation; account = box->browse_client; scope = box->account_scope;
                box->artist_images.clear();
            }
            personal_key = box->fanart_personal_key;
            for (const auto *id : {&box->artist_id, &box->next_artist_id, &box->page_artist_id})
                if (!id->empty() && std::find(wanted.begin(), wanted.end(), *id) == wanted.end()) wanted.push_back(*id);
            box->refresh_art();
        }
        if (personal_key != seen_personal_key) {
            // A changed personal key may find what the old one could not, or fix a rejected one.
            seen_personal_key = personal_key;
            for (auto &entry : known) if (entry.second.backdrop.empty()) entry.second.fanart_final = false;
            fanart_retry_at = {}; fanart_wait = retry_first;
        }
        // False when the account changed meanwhile: the answer belongs to nobody now.
        const auto publish = [&](const std::string &id, const Art &art) {
            std::lock_guard<std::mutex> lock(box->mutex);
            if (box->quit || active != box->generation || account != box->browse_client) return false;
            box->artist_images[id] = {art.portrait, art.backdrop};
            box->refresh_art();
            return true;
        };
        if (switched) {
            known.clear();
            std::map<std::string, ArtistImages> images;
            const auto now = int64_t(std::time(nullptr));
            const std::string tag = fanart::Store::key_tag(personal_key);
            if (account) for (auto &[id, entry] : store.account(scope)) {
                Art art;
                art.music_brainz_id = entry.music_brainz_id; // Still good when the answer has expired.
                art.fanart_final = entry.valid(now, tag);
                if (art.fanart_final && !entry.url.empty()) images[id].backdrop = art.backdrop = entry.url;
                known.emplace(id, std::move(art));
            }
            std::lock_guard<std::mutex> lock(box->mutex);
            if (box->quit || active != box->generation || account != box->browse_client) continue;
            box->artist_images = std::move(images);
            box->refresh_art();
        }
        // One request, then look again: the current artist may have changed.
        const auto now = clock::now();
        std::string id;
        bool ask_fanart = false;
        if (account) for (const auto &candidate : wanted) {
            const Art &art = known[candidate];
            ask_fanart = fanart_on && !art.fanart_final && !art.music_brainz_id.empty() && now >= fanart_retry_at;
            if (ask_fanart || (!art.info_done && now >= art.info_retry_at)) { id = candidate; break; }
        }
        idle = id.empty();
        if (dirty && now >= save_at) {
            // Off the render thread; a failed write is tried again with the next answer.
            store.save(); dirty = false; save_at = clock::now() + save_interval;
        }
        if (idle) continue;
        for (auto it = known.begin(); known.size() > max_known && it != known.end();) {
            if (std::find(wanted.begin(), wanted.end(), it->first) != wanted.end()) { ++it; continue; }
            { std::lock_guard<std::mutex> lock(box->mutex); box->artist_images.erase(it->first); }
            it = known.erase(it);
        }
        Art art = known[id];
        fanart::Lookup lookup;
        if (ask_fanart) {
            lookup = fanart::artist_background(art.music_brainz_id, fanart::project_key(), personal_key, fanart_send);
            if (lookup.outcome == fanart::Outcome::Retry) {
                fanart_retry_at = clock::now() + (lookup.refused ?
                    std::max(fanart_wait, retry_first * fanart::retry_refused_factor) : fanart_wait);
                fanart_wait = std::min(fanart_wait * 2, retry_max);
                continue;
            }
            fanart_wait = retry_first;
            art.fanart_final = true;
            art.backdrop = lookup.url;
        } else {
            subsonic::ArtistInfo info;
            std::string error;
            art.info_done = account->get_artist_info2(id, &info, &error);
            if (art.info_done) {
                for (const auto &candidate : {info.large_image_url, info.medium_image_url, info.small_image_url})
                    if (same_origin_portrait(account->server(), candidate)) { art.portrait = candidate; break; }
                // A corrected tag on the server overrides what an older answer was for. That
                // image stays until the new answer: a shown or prefetched URL never blinks.
                if (fanart::valid_mbid(info.music_brainz_id) && info.music_brainz_id != art.music_brainz_id) {
                    art.music_brainz_id = info.music_brainz_id;
                    art.fanart_final = false;
                }
            } else {
                art.info_wait = art.info_wait.count() ? std::min(art.info_wait * 2, retry_max) : retry_first;
                art.info_retry_at = clock::now() + art.info_wait;
            }
        }
        if (!publish(id, art)) continue;
        if (ask_fanart)
            dirty = store.put(scope, id, {art.music_brainz_id, art.backdrop,
                art.backdrop.empty() ? fanart::Store::key_tag(personal_key) : "", int64_t(std::time(nullptr))}) || dirty;
        known[id] = std::move(art);
    }
    if (dirty) store.save();
}
} // namespace app::smoke
