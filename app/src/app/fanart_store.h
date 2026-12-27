/* Navi5 — fanart.tv answers kept across restarts.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <utility>

namespace app::fanart {

/* Final answers only, per account scope (RecentContexts::scope, a hash) and
 * artist ID. The file never holds server addresses, portrait URLs or keys.
 * Single-threaded: the artwork worker owns it and its file I/O. */
class Store {
public:
    static constexpr size_t capacity = 1000;
    static constexpr int64_t found_seconds = 30 * 86400, none_seconds = 7 * 86400;
    struct Entry {
        std::string music_brainz_id;
        std::string url;       /* empty: fanart.tv has no usable image */
        std::string key_tag;   /* personal key a "no image" answer was given for */
        int64_t time = 0;      /* wall clock, seconds */
        /* The console clock may be wrong: an answer from the future is expired. */
        bool valid(int64_t now, const std::string &tag) const;
    };
    /* An empty path disables the file; a missing or corrupt one is an empty store. */
    explicit Store(std::string path);
    /* Entries of one account by artist ID, expired ones included. */
    std::map<std::string, Entry> account(const std::string &scope) const;
    /* False (nothing kept) without a path or scope, or for unusable values. */
    bool put(const std::string &scope, const std::string &artist, Entry entry);
    /* Whole file, atomically, 0600. */
    bool save() const;
    /* Short one-way tag that tells personal keys apart; empty for no key. */
    static std::string key_tag(const std::string &personal_key);
private:
    std::string path_;
    std::map<std::pair<std::string, std::string>, Entry> entries_;
};

} // namespace app::fanart
