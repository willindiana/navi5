/* Navi5 host app — the console services the app calls (pad, keyboard dialog,
 * audio port, users, memory), and the entry point.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Faked at the sce* level on purpose: nuvio_input.c (repeat, edges), ime.cpp and
 * gfx_pool.cpp above it are the app's own.
 */
#include "host.h"
#include "gfx/gfx.h"
#include "nuvio_input.h"
#include "ui_assets.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sstream>
#include <sys/mman.h>
#include <thread>
#include <unistd.h>
#include <vector>

int navi5_main();

namespace host {
Options options;
double fps;
void fail(const char *what)
{
    std::fprintf(stderr, "host: %s failed: %s\n", what, SDL_GetError());
    _exit(1);
}
/* The app never returns from main, and its workers never end: leave at once. */
void quit(int code)
{
    std::fflush(nullptr);
    _exit(code);
}
}

namespace {
using Clock = std::chrono::steady_clock;

/* --- Pad ---------------------------------------------------------------- */
uint32_t keys_down, taps, pad_down, script_down;
SDL_Gamepad *gamepad;

uint32_t key_button(SDL_Keycode key)
{
    switch (key) {
    case SDLK_UP: return NUVIO_BTN_UP;
    case SDLK_DOWN: return NUVIO_BTN_DOWN;
    case SDLK_LEFT: return NUVIO_BTN_LEFT;
    case SDLK_RIGHT: return NUVIO_BTN_RIGHT;
    case SDLK_RETURN: case SDLK_X: return NUVIO_BTN_CROSS;
    case SDLK_ESCAPE: case SDLK_C: return NUVIO_BTN_CIRCLE;
    case SDLK_BACKSPACE: case SDLK_SPACE: case SDLK_S: return NUVIO_BTN_SQUARE;
    case SDLK_T: return NUVIO_BTN_TRIANGLE;
    case SDLK_Q: return NUVIO_BTN_L1;
    case SDLK_E: return NUVIO_BTN_R1;
    case SDLK_TAB: return NUVIO_BTN_TOUCHPAD;
    case SDLK_O: return NUVIO_BTN_OPTIONS;
    default: return 0;
    }
}
uint32_t gamepad_button(int button)
{
    switch (button) {
    case SDL_GAMEPAD_BUTTON_DPAD_UP: return NUVIO_BTN_UP;
    case SDL_GAMEPAD_BUTTON_DPAD_DOWN: return NUVIO_BTN_DOWN;
    case SDL_GAMEPAD_BUTTON_DPAD_LEFT: return NUVIO_BTN_LEFT;
    case SDL_GAMEPAD_BUTTON_DPAD_RIGHT: return NUVIO_BTN_RIGHT;
    case SDL_GAMEPAD_BUTTON_SOUTH: return NUVIO_BTN_CROSS;
    case SDL_GAMEPAD_BUTTON_EAST: return NUVIO_BTN_CIRCLE;
    case SDL_GAMEPAD_BUTTON_WEST: return NUVIO_BTN_SQUARE;
    case SDL_GAMEPAD_BUTTON_NORTH: return NUVIO_BTN_TRIANGLE;
    case SDL_GAMEPAD_BUTTON_LEFT_SHOULDER: return NUVIO_BTN_L1;
    case SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER: return NUVIO_BTN_R1;
    case SDL_GAMEPAD_BUTTON_LEFT_STICK: return NUVIO_BTN_L3;
    case SDL_GAMEPAD_BUTTON_RIGHT_STICK: return NUVIO_BTN_R3;
    case SDL_GAMEPAD_BUTTON_START: return NUVIO_BTN_OPTIONS;
    case SDL_GAMEPAD_BUTTON_TOUCHPAD: case SDL_GAMEPAD_BUTTON_BACK: return NUVIO_BTN_TOUCHPAD;
    default: return 0;
    }
}

/* --- System keyboard ----------------------------------------------------- */
struct ImeParam { /* as app/src/platform/ime.cpp lays it out */
    int32_t user_id, type;
    uint64_t supported_languages;
    int32_t enter_label, input_method;
    void *filter;
    uint32_t option, max_text_length;
    uint16_t *input_text_buffer;
    float pos_x, pos_y;
    int32_t horizontal_alignment, vertical_alignment;
    const uint16_t *placeholder, *title;
    int8_t reserved[16];
};
static_assert(sizeof(ImeParam) == 96);
struct {
    int status = 0; /* 0 none, 1 running, 2 finished */
    int outcome = 0; /* 0 confirmed, 1 cancelled */
    ImeParam param{};
    std::u16string text;
} keyboard;

std::string utf8(const std::u16string &s)
{
    char *out = SDL_iconv_string("UTF-8", "UTF-16LE", reinterpret_cast<const char *>(s.c_str()), (s.size() + 1) * 2);
    std::string result = out ? out : "";
    SDL_free(out);
    return result;
}
void type_text(const char *s)
{
    char *out = SDL_iconv_string("UTF-16LE", "UTF-8", s, std::strlen(s) + 1);
    if (!out) return;
    keyboard.text += reinterpret_cast<const char16_t *>(out);
    SDL_free(out);
    if (keyboard.text.size() > keyboard.param.max_text_length) keyboard.text.resize(keyboard.param.max_text_length);
}
void close_keyboard(int outcome)
{
    if (outcome == 0) {
        std::memcpy(keyboard.param.input_text_buffer, keyboard.text.data(), keyboard.text.size() * 2);
        keyboard.param.input_text_buffer[keyboard.text.size()] = 0;
    }
    keyboard.outcome = outcome;
    keyboard.status = 2;
    SDL_StopTextInput(SDL_GetWindows(nullptr)[0]);
}
void keyboard_key(const SDL_KeyboardEvent &e)
{
    if (e.key == SDLK_RETURN) close_keyboard(0);
    else if (e.key == SDLK_ESCAPE) close_keyboard(1);
    else if (e.key == SDLK_BACKSPACE && !keyboard.text.empty()) {
        const bool pair = (keyboard.text.back() & 0xfc00) == 0xdc00 && keyboard.text.size() > 1;
        keyboard.text.resize(keyboard.text.size() - (pair ? 2 : 1));
    } else if (e.key == SDLK_V && (e.mod & SDL_KMOD_GUI)) {
        char *clip = SDL_GetClipboardText();
        type_text(clip);
        SDL_free(clip);
    }
}

/* --- Script --------------------------------------------------------------- */
uint32_t button_named(const std::string &n)
{
    static const struct { const char *name; uint32_t bit; } names[] = {
        {"up", NUVIO_BTN_UP}, {"down", NUVIO_BTN_DOWN}, {"left", NUVIO_BTN_LEFT}, {"right", NUVIO_BTN_RIGHT},
        {"cross", NUVIO_BTN_CROSS}, {"circle", NUVIO_BTN_CIRCLE}, {"square", NUVIO_BTN_SQUARE},
        {"triangle", NUVIO_BTN_TRIANGLE}, {"l1", NUVIO_BTN_L1}, {"r1", NUVIO_BTN_R1},
        {"options", NUVIO_BTN_OPTIONS}, {"touchpad", NUVIO_BTN_TOUCHPAD}};
    for (const auto &b : names) if (n == b.name) return b.bit;
    return 0;
}
/* One step at a time: a press is held for 50 ms, then 150 ms pass before the next. */
void run_script()
{
    static std::istringstream steps(host::options.script);
    static Clock::time_point release{}, next = Clock::now();
    auto now = Clock::now();
    if (script_down && now >= release) script_down = 0;
    std::string step;
    /* The clock is read again for each step: a capture takes a while. */
    while ((now = Clock::now()) >= next && steps >> step) {
        const size_t colon = step.find(':');
        const std::string verb = step.substr(0, colon), value = colon == std::string::npos ? "" : step.substr(colon + 1);
        next = now + std::chrono::milliseconds(200);
        if (verb == "wait") next = now + std::chrono::milliseconds(std::atoi(value.c_str()));
        else if (verb == "shot") {
            const std::string path = host::options.shots + "/" + value + ".png";
            if (!host::capture(path)) { std::fprintf(stderr, "host: cannot write %s\n", path.c_str()); host::quit(1); }
            std::printf("shot %s\n", path.c_str());
            next = now;
        } else if (verb == "text" && keyboard.status == 1) type_text(value.c_str());
        else if (verb == "enter" && keyboard.status == 1) close_keyboard(0);
        else if (verb == "fps") { std::printf("fps %.1f\n", host::fps); next = now; }
        else if (verb == "quit") host::quit(0);
        else if (const uint32_t bit = button_named(verb)) { script_down = bit; taps |= bit; release = now + std::chrono::milliseconds(50); }
        else { std::fprintf(stderr, "host: script step \"%s\" is unknown, or no keyboard is open for it\n", step.c_str()); host::quit(2); }
    }
}
} // namespace

namespace host {
void pump_events()
{
    SDL_Event e;
    while (SDL_PollEvent(&e)) {
        switch (e.type) {
        case SDL_EVENT_QUIT: quit(0);
        case SDL_EVENT_KEY_DOWN:
            if (e.key.key == SDLK_F11 && !e.key.repeat) toggle_fullscreen();
            else if (e.key.key == SDLK_F12 && !e.key.repeat) {
                const std::string path = options.shots + "/navi5-" + std::to_string(SDL_GetTicks()) + ".png";
                std::printf(capture(path) ? "shot %s\n" : "cannot write %s\n", path.c_str());
                std::fflush(stdout);
            } else if (keyboard.status == 1) keyboard_key(e.key);
            else if (!e.key.repeat && !(e.key.mod & SDL_KMOD_GUI)) { const uint32_t b = key_button(e.key.key); keys_down |= b; taps |= b; }
            break;
        case SDL_EVENT_KEY_UP: keys_down &= ~key_button(e.key.key); break;
        case SDL_EVENT_TEXT_INPUT: if (keyboard.status == 1) type_text(e.text.text); break;
        case SDL_EVENT_WINDOW_FOCUS_LOST: keys_down = 0; break;
        case SDL_EVENT_GAMEPAD_ADDED: if (!gamepad) gamepad = SDL_OpenGamepad(e.gdevice.which); break;
        case SDL_EVENT_GAMEPAD_REMOVED:
            if (gamepad && SDL_GetGamepadID(gamepad) == e.gdevice.which) { SDL_CloseGamepad(gamepad); gamepad = nullptr; pad_down = 0; }
            break;
        case SDL_EVENT_GAMEPAD_BUTTON_DOWN: { const uint32_t b = gamepad_button(e.gbutton.button); pad_down |= b; taps |= b; break; }
        case SDL_EVENT_GAMEPAD_BUTTON_UP: pad_down &= ~gamepad_button(e.gbutton.button); break;
        }
    }
    run_script();
    /* 60 frames a second as on the console, also on a 120 Hz Mac or a hidden window. */
    static auto due = Clock::now();
    due = std::max(due + std::chrono::microseconds(16667), Clock::now() - std::chrono::milliseconds(50));
    std::this_thread::sleep_until(due);
}

void draw_keyboard()
{
    if (keyboard.status != 1) return;
    const bool secret = keyboard.param.option & 4;
    const std::string typed = secret ? std::string(keyboard.text.size(), '*') : utf8(keyboard.text);
    const bool hint = typed.empty() && keyboard.param.placeholder;
    gfx::fill({0, 0, gfx::W, gfx::H}, 0x90000000u);
    gfx::fill({460, 400, 1000, 240}, 0xff20232bu, 24);
    gfx::text(500, 456, utf8(reinterpret_cast<const char16_t *>(keyboard.param.title)), {gfx::SemiBold, 28, 920}, 0xffffffffu);
    gfx::fill({500, 484, 920, 64}, 0xff0e1015u, 12);
    gfx::text(520, 526, hint ? utf8(reinterpret_cast<const char16_t *>(keyboard.param.placeholder)) : typed + "|",
              {gfx::Medium, 28, 880}, hint ? 0xff7a7f8cu : 0xffffffffu);
    gfx::text(500, 602, "Host keyboard: Return confirms, Esc cancels, Cmd+V pastes", {gfx::Medium, 22, 920}, 0xff9aa0adu);
}
}

extern "C" {
/* --- libScePad --- */
int scePadInit(void) { return 0; }
int scePadOpen(int, int type, int, void *) { return type == 0 ? 1 : -1; } /* no TV or media remote */
int scePadClose(int) { return 0; }
int scePadRead(int, void *, int) { return 0; }
int scePadReadState(int, void *data)
{
    /* pad_data in nuvio_input.c: buttons, four stick bytes, L2/R2, motion, touch. */
    auto *bytes = static_cast<uint8_t *>(data);
    std::memset(bytes, 0, 148);
    const uint32_t buttons = keyboard.status == 1 ? 0 : keys_down | pad_down | script_down | taps;
    taps = 0; /* a tap shorter than a frame still counts once */
    std::memcpy(bytes, &buttons, 4);
    std::memset(bytes + 4, 128, 4);
    if (gamepad) {
        const SDL_GamepadAxis axes[] = {SDL_GAMEPAD_AXIS_LEFTX, SDL_GAMEPAD_AXIS_LEFTY, SDL_GAMEPAD_AXIS_RIGHTX, SDL_GAMEPAD_AXIS_RIGHTY};
        for (int i = 0; i < 4; ++i) bytes[4 + i] = uint8_t((SDL_GetGamepadAxis(gamepad, axes[i]) + 32768) >> 8);
        bytes[8] = uint8_t(SDL_GetGamepadAxis(gamepad, SDL_GAMEPAD_AXIS_LEFT_TRIGGER) >> 7);
        bytes[9] = uint8_t(SDL_GetGamepadAxis(gamepad, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER) >> 7);
    }
    return 0;
}
int scePadSetVibrationMode(int, int) { return 0; }
int scePadSetVibration(int, const void *) { return 0; }
int scePadSetTriggerEffect(int, const void *) { return 0; }
int scePadSetLightBar(int, const void *) { return 0; }
int scePadResetLightBar(int) { return 0; }

/* --- System and user services --- */
int sceUserServiceInitialize(void *) { return 0; }
int sceUserServiceGetLoginUserIdList(int users[4]) { users[0] = 1; users[1] = users[2] = users[3] = -1; return 0; }
int sceUserServiceGetForegroundUser(int32_t *user) { *user = 1; return 0; }
int sceSystemServiceHideSplashScreen(void) { return 0; }
int sceSystemServiceGetStatus(void *status) { std::memset(status, 0, 260); return 0; }
int sceSystemServiceParamGetInt(int, int *value) { *value = host::options.language; return 0; }
int sceCommonDialogInitialize(void) { return 0; }
int sceSysmoduleLoadModule(uint16_t) { return 0; }

/* --- Keyboard dialog --- */
int sceImeDialogInit(const ImeParam *param, const void *)
{
    keyboard.param = *param;
    keyboard.text = reinterpret_cast<const char16_t *>(param->input_text_buffer);
    keyboard.status = 1;
    keys_down = taps = 0;
    SDL_StartTextInput(SDL_GetWindows(nullptr)[0]);
    return 0;
}
int sceImeDialogGetStatus(void) { return keyboard.status; }
int sceImeDialogGetResult(int32_t *result) { *result = keyboard.outcome; return 0; }
int sceImeDialogAbort(void) { if (keyboard.status == 1) close_keyboard(1); return 0; }
int sceImeDialogTerm(void) { keyboard.status = 0; keyboard.text.clear(); return 0; }

/* --- Audio port: silent, but it takes as long as the sound would --- */
int sceAudioOutInit(void) { return 0; }
int sceAudioOutOpen(int, int, int, unsigned, unsigned, unsigned) { return 1; }
int sceAudioOutClose(int) { return 0; }
int sceAudioOutOutput(int, const void *)
{
    static Clock::time_point due{};
    const auto block = std::chrono::microseconds(2048 * 1000000ll / 48000);
    due = std::max(due, Clock::now() - block) + block;
    std::this_thread::sleep_until(due);
    return 0;
}

/* --- libkernel --- */
int sceKernelDlsym(int, const char *, void **) { return -1; }
int sceKernelLoadStartModule(const char *, size_t, const void *, unsigned, void *, int *) { return -1; }
const char *sceKernelGetFsSandboxRandomWord(void) { return nullptr; }
int sceKernelAllocateDirectMemory(off_t, off_t, size_t, size_t, int, off_t *physical) { *physical = 0; return 0; }
int sceKernelMapDirectMemory(void **address, size_t bytes, int, int, off_t, size_t)
{
    *address = mmap(nullptr, bytes, PROT_READ | PROT_WRITE, MAP_ANON | MAP_PRIVATE, -1, 0);
    return *address == MAP_FAILED ? -1 : 0;
}

/* --- Fonts: ui_assets.c embeds them with ELF directives; read the same files --- */
#define FONT(name, file) \
    ui_asset ui_asset_font_##name(void) \
    { \
        size_t size = 0; \
        void *data = SDL_LoadFile(NAVI5_HOST_APP_DIR "/assets/fonts/" file, &size); \
        if (!data) host::fail(file); \
        return {static_cast<const uint8_t *>(data), size}; \
    }
FONT(inter_regular, "Inter-Regular.ttf")
FONT(inter_medium, "Inter-Medium.ttf")
FONT(inter_semibold, "Inter-SemiBold.ttf")
FONT(inter_bold, "Inter-Bold.ttf")
FONT(roboto_regular, "Roboto-Regular.ttf")
FONT(roboto_bold, "Roboto-Bold.ttf")
FONT(naskh_regular, "NotoNaskhArabicUI-Regular.ttf")
FONT(naskh_bold, "NotoNaskhArabicUI-Bold.ttf")
FONT(noto_emoji, "NotoEmoji.ttf")
FONT(noto_symbols, "NotoSansSymbols-Subset.ttf")
}

int main(int argc, char **argv)
{
    auto &o = host::options;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        const char *value = i + 1 < argc ? argv[i + 1] : nullptr;
        if (a == "--headless") o.headless = true;
        else if (a == "--4k") { o.width = 3840; o.height = 2160; }
        else if (value && a == "--language") { o.language = std::atoi(value); ++i; }
        else if (value && a == "--script") { o.script = value; ++i; }
        else if (value && a == "--shots") { o.shots = value; ++i; }
        else { std::fprintf(stderr, "navi5-host: bad argument %s (start it with run.py)\n", a.c_str()); return 2; }
    }
    if (!std::getenv("NAVI5_HOST_PROFILE")) { std::fprintf(stderr, "navi5-host: start it with run.py\n"); return 2; }
    std::setvbuf(stdout, nullptr, _IOLBF, 0);
    navi5_main();
}
