/* Navi5 — fanart.tv answers kept across restarts.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "app/fanart_store.h"
#include "app/fanart.h"
#include "app/recent_contexts.h"

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <memory>
#include <sys/stat.h>
#include <unistd.h>

extern "C" {
#include "cJSON.h"
}

namespace app::fanart {
namespace {

constexpr size_t kMaxFile = 4u << 20, kMaxId = 256;
constexpr double kMaxTime = 1e12;

bool hex(const std::string &s, size_t size)
{
    return s.size() == size && s.find_first_not_of("0123456789abcdef") == std::string::npos;
}

bool usable(const std::string &scope, const std::string &artist, const Store::Entry &e)
{
    return hex(scope, 64) && !artist.empty() && artist.size() <= kMaxId && artist.find('\0') == std::string::npos &&
        valid_mbid(e.music_brainz_id) && (e.url.empty() || asset_url(e.url) == e.url) &&
        (e.key_tag.empty() || hex(e.key_tag, 16)) && e.time >= 0 && double(e.time) <= kMaxTime;
}

bool field(const cJSON *o, const char *k, std::string &out)
{
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(o, k);
    if (!cJSON_IsString(v)) return false;
    out = v->valuestring;
    return true;
}

std::string read_file(const std::string &path)
{
    const int fd = open(path.c_str(), O_RDONLY | O_NOFOLLOW | O_NONBLOCK);
    if (fd < 0) return {};
    struct stat st;
    std::string body;
    bool ok = fstat(fd, &st) == 0 && S_ISREG(st.st_mode) && st.st_size > 0 && size_t(st.st_size) <= kMaxFile;
    if (ok) body.resize(size_t(st.st_size));
    size_t got = 0;
    while (ok && got < body.size()) {
        const ssize_t n = read(fd, &body[got], body.size() - got);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) ok = false;
        else got += size_t(n);
    }
    close(fd);
    // cJSON strings truncate at a NUL, raw or escaped: refuse both.
    if (!ok || body.find('\0') != std::string::npos || body.find("\\u0000") != std::string::npos) return {};
    return body;
}

} // namespace

bool Store::Entry::valid(int64_t now, const std::string &tag) const
{
    if (time > now) return false;
    return url.empty() ? now - time < none_seconds && key_tag == tag : now - time < found_seconds;
}

std::string Store::key_tag(const std::string &personal_key)
{
    return RecentContexts::scope("fanart-personal-key", personal_key).substr(0, 16);   // SHA-256, empty for no key
}

Store::Store(std::string path) : path_(std::move(path))
{
    if (path_.empty()) return;
    const std::string body = read_file(path_);
    std::unique_ptr<cJSON, decltype(&cJSON_Delete)> root(cJSON_ParseWithLength(body.data(), body.size()), &cJSON_Delete);
    const cJSON *rows = cJSON_GetObjectItemCaseSensitive(root.get(), "artists");
    if (!cJSON_IsArray(rows)) return;
    for (const cJSON *r = rows->child; r && entries_.size() < capacity; r = r->next) {
        std::string scope, artist;
        Entry e;
        const cJSON *time = cJSON_GetObjectItemCaseSensitive(r, "time");
        if (!field(r, "account", scope) || !field(r, "artist", artist) || !field(r, "mbid", e.music_brainz_id) ||
            !field(r, "url", e.url) || !field(r, "key", e.key_tag) || !cJSON_IsNumber(time) ||
            !(time->valuedouble >= 0 && time->valuedouble <= kMaxTime)) continue;
        e.time = int64_t(time->valuedouble);
        if (usable(scope, artist, e)) entries_[{scope, artist}] = std::move(e);
    }
}

std::map<std::string, Store::Entry> Store::account(const std::string &scope) const
{
    std::map<std::string, Entry> out;
    if (scope.empty()) return out;
    for (auto it = entries_.lower_bound({scope, {}}); it != entries_.end() && it->first.first == scope; ++it)
        out.emplace(it->first.second, it->second);
    return out;
}

bool Store::put(const std::string &scope, const std::string &artist, Entry entry)
{
    if (path_.empty() || !usable(scope, artist, entry)) return false;
    // Oldest out first; entries from the future (a clock set back) are worthless and go before those.
    const int64_t now = entry.time;
    const auto age = [now](const auto &row) { return row.second.time > now ? -1 : row.second.time; };
    entries_.erase({scope, artist});
    while (entries_.size() >= capacity)
        entries_.erase(std::min_element(entries_.begin(), entries_.end(),
                                        [&](const auto &a, const auto &b) { return age(a) < age(b); }));
    entries_.emplace(std::make_pair(scope, artist), std::move(entry));
    return true;
}

bool Store::save() const
{
    if (path_.empty()) return true;
    std::unique_ptr<cJSON, decltype(&cJSON_Delete)> root(cJSON_CreateObject(), &cJSON_Delete);
    cJSON *rows = cJSON_AddArrayToObject(root.get(), "artists");
    for (const auto &[id, e] : entries_) {
        cJSON *r = cJSON_CreateObject();
        cJSON_AddItemToArray(rows, r);
        cJSON_AddStringToObject(r, "account", id.first.c_str());
        cJSON_AddStringToObject(r, "artist", id.second.c_str());
        cJSON_AddStringToObject(r, "mbid", e.music_brainz_id.c_str());
        cJSON_AddStringToObject(r, "url", e.url.c_str());
        cJSON_AddStringToObject(r, "key", e.key_tag.c_str());
        cJSON_AddNumberToObject(r, "time", double(e.time));
    }
    std::unique_ptr<char, decltype(&std::free)> text(cJSON_PrintUnformatted(root.get()), &std::free);
    if (!text) return false;
    const size_t len = std::strlen(text.get());
    if (len > kMaxFile) return false;
    const auto slash = path_.rfind('/');
    if (slash != std::string::npos && slash > 0) mkdir(path_.substr(0, slash).c_str(), 0700);
    const std::string tmp = path_ + ".tmp";
    unlink(tmp.c_str());
    const int fd = open(tmp.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW, 0600);
    if (fd < 0) return false;
    size_t put = 0;
    while (put < len) {
        const ssize_t n = write(fd, text.get() + put, len - put);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) break;
        put += size_t(n);
    }
    bool ok = put == len && fsync(fd) == 0;
    ok = close(fd) == 0 && ok;
    ok = ok && std::rename(tmp.c_str(), path_.c_str()) == 0;
    if (!ok) unlink(tmp.c_str());
    return ok;
}

} // namespace app::fanart
