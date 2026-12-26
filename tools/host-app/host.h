/* Navi5 host app — shared between the fake GPU and the fake platform.
 * SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once
#include <SDL3/SDL.h>
#include <string>

namespace host {
struct Options {
    int width = 1920, height = 1080; /* canvas: what the app sees as the display */
    bool headless = false;           /* hidden window, for scripts and captures */
    int language = 1;                /* console language id; 1 = English (US) */
    std::string script;              /* see README.md */
    std::string shots = ".";         /* where captures go */
};
extern Options options;
extern double fps;                   /* over the last second */
[[noreturn]] void fail(const char *what);
[[noreturn]] void quit(int code);
void pump_events();                  /* SDL events and the script, once per frame */
void draw_keyboard();                /* the fake system keyboard, over the frame */
bool capture(const std::string &path); /* the canvas as PNG */
void toggle_fullscreen();
}
