# Navi5 on a Mac

Runs the real app in a window, for quick work on screens, navigation and text.
Everything above the console's system calls is the shipped code; this folder
supplies the GPU runtime (on OpenGL), pad, keyboard, audio port and storage.

```sh
brew install sdl3 freetype harfbuzz fribidi libpng jpeg-turbo webp ffmpeg pkgconf
python3 tools/host-app/run.py                    # signed in to a made-up library
python3 tools/host-app/run.py --scenario long    # see --help for all scenarios
```

It rebuilds what changed, starts a small Subsonic server on loopback with
invented music, and removes its profile when it ends. It never needs your own
server or a console.

| Pad | Keyboard | Pad | Keyboard |
|---|---|---|---|
| D-pad | arrows | L1 / R1 | Q / E |
| Cross | Return, X | Touchpad | Tab |
| Circle | Esc, C | Options | O |
| Square | Backspace, Space, S | Full screen | F11 |
| Triangle | T | Capture (PNG) | F12 |

A connected controller works too. While the text field is open, type normally:
Return confirms, Esc cancels.

## Scripts and captures

```sh
python3 tools/host-app/run.py --headless --shots /tmp/navi5 \
  --script "wait:3000 down down cross wait:1500 shot:album quit"
```

Steps run in order: button names (`up`, `cross`, `l1`, `options` …), `wait:MS`,
`shot:NAME`, `text:WORD` and `enter` (text field open), `fps`, `quit`. `{server}`
becomes the test server's address. Runs side by side do not disturb each other.

## What it does not show

- Audio is decoded and timed but silent.
- GPU limits, memory pressure, HDR, real frame times, TV overscan. The UI and
  blur shaders are rewritten here, as the repository has only their PS5 bytecode;
  the glass shader is the app's own.
- Console fonts: Japanese, Korean, Chinese and Thai use a macOS font with other
  metrics, so check line breaks in those languages on a console.
- Sleep, background, the system keyboard, FFmpeg as built for the PS5, crashes.
- Phone sign-in is off, because it listens on your network; `--lan` turns it on.

So a pass here does not replace the PS5 test in the PR template.
