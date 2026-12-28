/* Navi5 — optional Fanart.tv widescreen artist artwork.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "app/fanart.h"

#if __has_include("fanart_project_key.h")
#include "fanart_project_key.h"
#endif
#ifndef NAVI5_FANART_PROJECT_KEY
#define NAVI5_FANART_PROJECT_KEY ""
#endif

extern "C" {
#include "cJSON.h"
}

#include <cmath>
#include <cstdlib>
#include <memory>

namespace app::fanart {
namespace {

bool valid_key(const std::string &key)
{
    if (key.empty() || key.size() > 128) return false;
    for (unsigned char c : key)
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
              (c >= '0' && c <= '9') || c == '_' || c == '-')) return false;
    return true;
}

int field(const cJSON *object, const char *name)
{
    const cJSON *value = cJSON_GetObjectItemCaseSensitive(object, name);
    double number = 0;
    if (cJSON_IsNumber(value)) {
        number = value->valuedouble;
    } else if (cJSON_IsString(value) && value->valuestring) {
        char *end = nullptr;
        number = std::strtod(value->valuestring, &end);
        if (end == value->valuestring || *end != '\0') return 0;
    } else {
        return 0;
    }
    return std::isfinite(number) && number >= 0 && number <= 100000 && number == std::floor(number) ?
        static_cast<int>(number) : 0;
}

} // namespace

bool valid_mbid(const std::string &id)
{
    if (id.size() != 36) return false;
    for (size_t i = 0; i < id.size(); ++i) {
        const unsigned char c = id[i];
        if (i == 8 || i == 13 || i == 18 || i == 23) {
            if (c != '-') return false;
        } else if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'))) {
            return false;
        }
    }
    return true;
}

std::string asset_url(std::string url)
{
    const std::string http = "http://assets.fanart.tv/";
    const std::string https = "https://assets.fanart.tv/";
    if (url.compare(0, http.size(), http) == 0) url.replace(0, http.size(), https);
    if (url.size() >= 1024 || url.compare(0, https.size(), https) != 0 || url.size() == https.size()) return {};
    for (unsigned char c : url)
        if (c <= 32 || c == 127 || c == '#' || c == '\\') return {};
    return url;
}

const char *project_key() { return NAVI5_FANART_PROJECT_KEY; }
bool available() { return valid_key(project_key()); }

Lookup artist_background(const std::string &music_brainz_id, const std::string &key,
                         const std::string &personal_key, const subsonic::HttpSend &send)
{
    if (!valid_mbid(music_brainz_id) || !valid_key(key) || !send) return {};
    std::vector<std::string> headers{"api-key: " + key};
    if (valid_key(personal_key))
        headers.emplace_back("client-key: " + personal_key);
    const subsonic::HttpResponse response = send("GET", "https://webservice.fanart.tv/v3.2/music/" + music_brainz_id,
                                                 headers, "");
    // 404: fanart.tv has nothing for this artist, a final answer; its error text is
    // the sender's, as for every status from 400 up. Anything else that is not a
    // clean 2xx (no response, 401/403 key trouble, 429, 5xx) is retried later; the
    // caller keeps showing the existing artwork meanwhile.
    if (response.failure == subsonic::LoginFailure::None && response.status == 404)
        return {};
    if (!response.ok() || response.failure != subsonic::LoginFailure::None || !response.error.empty())
        // The sender reports a rate limit (429) as 499, like the 4xx it does not tell apart.
        return {Outcome::Retry, {}, response.status == 401 || response.status == 403 || response.status == 499};
    std::unique_ptr<cJSON, decltype(&cJSON_Delete)> root(cJSON_ParseWithLength(response.body.data(), response.body.size()), &cJSON_Delete);
    // Not an answer from fanart.tv (cut short, or something else replied): never kept as "no image".
    if (!cJSON_IsObject(root.get())) return {Outcome::Retry, {}, false};
    const cJSON *images = cJSON_GetObjectItemCaseSensitive(root.get(), "artistbackground");
    if (!cJSON_IsArray(images)) return {};
    int best_likes = -1;
    std::string best_url;
    const cJSON *image = nullptr;
    cJSON_ArrayForEach(image, images) {
        const int width = field(image, "width"), height = field(image, "height");
        if (width < 1280 || height < 720 || width * 9 != height * 16) continue;
        const cJSON *url = cJSON_GetObjectItemCaseSensitive(image, "url");
        if (!cJSON_IsString(url) || !url->valuestring) continue;
        std::string candidate = asset_url(url->valuestring);
        const int likes = field(image, "likes");
        if (!candidate.empty() && likes > best_likes) {
            best_likes = likes;
            best_url = std::move(candidate);
        }
    }
    if (best_url.empty()) return {};
    return {Outcome::Found, std::move(best_url), false};
}

} // namespace app::fanart
