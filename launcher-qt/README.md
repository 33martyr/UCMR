# Uncharted Launcher: Qt window

The launcher, in one folder: `native/` is the launcher itself (the core, pages, updates, game setup and the game
starter, built by `native/build.sh` into `uncharted_native.dll` / `libuncharted_native.so` / `.dylib`), and the rest is
its window in Qt 6, written in C++ only. The window loads the core and runs it in its own process; there is no QML and
no Python part.

## How it works

- `src/backend.cpp` opens the core (`un_core_open`), sends it each request as a JSON message (`un_core_send`) and
  calls its timers about every 50 ms (`un_core_tick`). The core answers with the window's model and events.
- The model: game cards, tabs, status line, PLAY, the update line, and the shown tab's page. Pages are trees of
  sections, rows and controls that `native/pages.cpp` builds (`un_page`); a click goes back to `un_page_act`, which
  says what changes.
- Questions and messages arrive as dialog events: message boxes are the window's own dialog, file and folder pickers
  native Qt dialogs, and the answer goes back to the core, which carries on from there.
- `--play u1 | u2 | u3` starts that game at once; the window stays hidden unless the core asks something, and the
  program ends with the game.
- `--self-check`: the window and the core load, the core gets ready, then the launcher closes (the package checks).

## Controller

The window works with a game controller alone (Steam Deck, a TV PC). `src/backend.cpp` reads the controllers every
30 ms through `un_pad_nav` (`native/gamepads.cpp`, the same SDL3 the game uses) and only while the launcher is the
active window, so a running game keeps its controller. A yellow outline shows the focused control while a controller
or the keyboard is in use; moving the mouse hides it.

| Controller | Keyboard | Does |
| --- | --- | --- |
| D-pad, left stick | arrow keys | move the focus (held: repeats); the page scrolls with it |
| A | Enter, Space | click, switch, pick, open a list |
| B | Escape | close the message box (Cancel / No) or the list; leave a text box; else back to the tabs |
| X | Delete | clear a Controls slot (a right-click) |
| LB / RB | | previous / next tab |
| LT / RT | | previous / next game |
| Start | | PLAY (not STOP) |
| | Tab, Shift+Tab | next / previous control |

The first press only shows where the focus is. The controls only declare themselves (`ui::navTarget` in `src/ui.cpp`:
an id and what A / Enter and X / Delete do; the bands `navZone` and page columns `navColumn`); `src/navigator.cpp`
walks them, moves the focus, scrolls the page and runs the actions, and `ui::focusRing` draws the outline.

## Editing the look

The window is built from Qt Quick's own items (rectangles, texts, text boxes, mouse areas, positioners, flickables)
in C++, so it renders exactly as the earlier QML window did.

- `src/theme.h`: every colour, radius, size and font.
- `src/window.cpp`: the window layout (picture, game cards, tabs, page, PLAY bar), the message box and the CONTROLS
  binding capture. A page with sections of its own (Multiplayer: Import, Account, Crossplay, Storage) lists them in a
  second side bar left of it (`showPage`); `native/pages.cpp` (`mp_layout`) says which there are and which one is open.
- `src/page.cpp`: how a page's sections are placed (two columns from 900 px wide), a section card, one setting row,
  the foldable groups, and which control draws which element (`NodeView`).
- `src/controls.cpp`: the controls (`pillButton`, `toggleSwitch`, `choiceBar`, `dropdownBox`, `chipButton`,
  `inputField`, `logView`, `ProgressLine`, `presetCard`, `padIcon`) and the scroll bars.
- `src/effects.cpp`: the frosted-glass looks (blurred background, the game cards' glass, the page's rounded edges).

Open `CMakeLists.txt` in Qt Creator with the Qt 6 kit. A page's sections and rows are written in `native/pages.cpp`.

`--screenshots <folder>` is a maintainer check (`src/shots.cpp`): it saves the window as PNG files for every game and
tab (and an open list, the controller outline, a message box), without showing it, to compare two builds pixel by
pixel. Run it on a test copy of the launcher (`UNCHARTED_LAUNCHER_ROOT`), never on a player's install.

## Building (Windows)

`tools/package_windows.sh` builds it with MSYS2 CLANG64's Qt. By hand:

```
cmake -S launcher-qt -B build-qt -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++
ninja -C build-qt UCMRLauncher
```

It needs Qt Quick's private headers (`Qt6::QuickPrivate`), which Qt's own builds, MSYS2 and aqtinstall include.

## Running

The program looks for `launcher/native/uncharted_native.dll` (the installed package's layout) in its own folder and up
to five folders above. For development:

- `UNCHARTED_LAUNCHER_ROOT`: the launcher folder.
- `UNCHARTED_QT_TAB`: open on this tab.
