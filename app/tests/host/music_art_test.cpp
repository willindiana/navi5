/* Navi5 — artwork fetched ahead of its song, and what may be kept on disk.
 * The real gfx/art.cpp over a fake loader, renderer and clock; no network.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "gfx/art.h"
#include "gfx/gfx_pool.h"
#include "ui_canvas.h"
#include "ui_image.h"
#include <cassert>
#include <iostream>
#include <map>
#include <vector>

#ifndef __THROW
#define __THROW   // glibc declares its functions with it; the definition must agree
#endif
static double fake_now = 1000;
extern "C" int fake_clock_gettime(clockid_t, struct timespec *out) __THROW
{
    out->tv_sec = static_cast<time_t>(fake_now);
    out->tv_nsec = static_cast<long>((fake_now - static_cast<double>(out->tv_sec)) * 1e9);
    return 0;
}
// One slot per handle: 0 loading, 1 decoded, 2 failed.
struct Slot { std::string url; int state; bool ahead; };
static std::map<int, Slot> slots;
static int next_handle = 0, fetches = 0, textures = 0;
static ui_image picture{nullptr, 1920, 1080};
static int ask(const char *url, bool ahead)
{
    for (auto &slot : slots)
        if (slot.second.url == url) { slot.second.ahead = slot.second.ahead && ahead; return slot.first; }
    ++fetches;
    slots[next_handle] = {url, 0, ahead};
    return next_handle++;
}
static void answer(const char *url, int state) { for (auto &slot : slots) if (slot.second.url == url) slot.second.state = state; }
extern "C" {
int ui_image_request(const char *url, int, int, int) { return ask(url, false); }
int ui_image_prefetch(const char *url, int, int) { return ask(url, true); }
int ui_image_alive(int handle) { return slots.count(handle); }
void ui_image_release(int handle) { slots.erase(handle); }
int ui_image_retry(int handle)
{
    if (slots.count(handle) && slots[handle].state == 2) { slots[handle].state = 0; ++fetches; }
    return handle;
}
const ui_image *ui_image_get(int handle, int *failed)
{
    *failed = !slots.count(handle) || slots[handle].state == 2;
    return slots.count(handle) && slots[handle].state == 1 ? &picture : nullptr;
}
void evo_bt(const char *, ...) {}
void evo_boot_log(const char *, ...) {}
}
namespace gfx {
size_t pool_size() { return 512u * 1024 * 1024; }
Texture *texture_from_pixels(const uint32_t *, int, int, int) { return nullptr; }
Texture *texture_from_image(const ui_image *) { ++textures; return reinterpret_cast<Texture *>(1); }
void texture_release(Texture *) {}
void fill(const Rect &, uint32_t, float) {}
void image(const Rect &, const Texture *, float, float, bool) {}
}

int main()
{
    // Kept on disk: fanart.tv's own image paths only.
    assert(ui_image_cacheable("https://assets.fanart.tv/fanart/music/fixture/artistbackground/image-1.jpg"));
    for (const char *url : {"http://assets.fanart.tv/image.jpg", "https://assets.fanart.tv", "https://assets.fanart.tv/",
                            "https://assets.fanart.tv.example.invalid/image.jpg", "https://assets.fanart.tv@example.invalid/image.jpg",
                            "https://example.invalid/https://assets.fanart.tv/image.jpg", "https://Xassets.fanart.tv/image.jpg",
                            "https://assets.fanart.tv/image.jpg?key=fixture", "https://assets.fanart.tv:8443/image.jpg",
                            "https://music.example.invalid/rest/getCoverArt?u=user&t=token&s=salt&id=al-1&size=720"})
        assert(!ui_image_cacheable(url));

    const auto frames = [](int n, const std::vector<std::string> &wanted) {
        for (int i = 0; i < n; ++i) { fake_now += 1 / 60.; art::tick(); for (const auto &url : wanted) art::prefetch(url, 1920, 1080); }
    };
    // Asked for every frame, fetched once; drawn from that same fetch, on its first frame.
    frames(600, {"one", "two"});
    assert(fetches == 2 && slots.size() == 2 && slots[0].ahead && slots[1].ahead);
    answer("one", 1);
    frames(600, {"one", "two"});
    assert(fetches == 2 && textures == 0);
    frames(1, {"one", "two"});
    assert(art::get("one", 1920, 1080) && fetches == 2 && textures == 1 && slots.size() == 1); // Decoded copy freed.
    frames(600, {"one", "two"});
    assert(art::get("one", 1920, 1080) && fetches == 2 && textures == 1);
    // On its way when its song starts: moved to the front, not fetched again.
    assert(!art::get("two", 1920, 1080) && fetches == 2 && !slots[1].ahead);
    answer("two", 1);
    frames(1, {"two"});
    assert(art::get("two", 1920, 1080) && fetches == 2 && slots.empty());

    // A failure is known without drawing, is not asked for in a loop, and recovers.
    frames(1, {"bad"}); answer("bad", 2); frames(1, {"bad"});
    assert(art::failed("bad") && slots.empty() && fetches == 3);
    frames(29 * 60, {"bad"}); assert(fetches == 3 && !art::get("bad", 1920, 1080) && fetches == 3);
    frames(2 * 60, {"bad"}); assert(fetches == 4 && art::failed("bad") && slots.begin()->second.ahead);
    answer("bad", 2); frames(50 * 60, {"bad"}); assert(fetches == 4); // Longer each time.
    frames(11 * 60, {"bad"}); assert(fetches == 5);
    answer("bad", 1); frames(1, {"bad"});
    assert(art::get("bad", 1920, 1080) && !art::failed("bad") && fetches == 5 && slots.empty());

    // Skipping through songs: undrawn pictures (8 MB each) go soon after nobody wants them.
    size_t most = 0;
    for (int song = 0; song < 100; ++song) {
        const std::string now = "skip" + std::to_string(song), next = "skip" + std::to_string(song + 1);
        frames(60, {now, next});
        for (auto &slot : slots) slot.second.state = 1;
        most = std::max(most, slots.size());
    }
    assert(most <= 9);
    frames(400, {}); assert(slots.empty());
    // A cover that arrived but was never drawn is not kept for ever either.
    art::get("cover", 720, 720); answer("cover", 1);
    frames(3000, {}); assert(slots.size() == 1);
    frames(700, {}); assert(slots.empty());
    std::cout << "PASS: fanart cache rule, prefetch reuse, back-off, dropped pictures\n";
}
