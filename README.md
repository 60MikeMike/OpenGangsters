# OpenGangsters

**Gangsters: Organised Crime, rebuilt for modern Windows. Under the correct conditions, meaning installing the exe file in the right path on Heroic games launcher, it can work on Linux as well.**

OpenGangsters is a reimplementation of *Gangsters: Organised Crime* (Hothouse Creations, 1998), written from scratch in
C++20 on SDL3. Its aim is to play exactly like the original: the same city, the same rules, the same rival gangs, the
same police and F.B.I., now running natively on 64-bit Windows 10 and 11.

> **You need your own copy of the original game.** OpenGangsters ships no game content. It reads the art, sound, music,
> cutscenes and scenarios from an installed copy of *Gangsters: Organised Crime*, either the GOG.com release or the
> original CD version.

## Download

Get `OpenGangsters-Setup-1.0.exe` from the [Releases](../../releases) page and run it.

The setup:

1. looks for *Gangsters: Organised Crime* (GOG.com's registry entries, the original game's own registry key, then the
   usual install folders) and fills in the folder for you;
2. checks that the folder really holds the game's files;
3. installs OpenGangsters to Program Files, with Start menu and optional desktop shortcuts.

No Visual C++ redistributable or other runtime is needed.

## Features

- **The original game, faithfully rebuilt.** The simulation, the management book, the street view and the menus follow
  the original game's behaviour, checked against the 1998 release.
- **Runs natively on 64-bit Windows.** No compatibility modes, no virtual machine, no 256-colour desktop tricks.
- **Modern display sizes.** Windowed or borderless fullscreen, from 640x480 up to 3840x2160.
- **Your saves are safe.** Saves, settings and the Hall of Fame live in `%APPDATA%\OpenGangsters`, so they survive
  reinstalls and upgrades; uninstalling asks before deleting them. The original game's folder is only read, never
  written to.
- **Cutscenes and soundtrack.** The original Smacker videos and the GOG.com soundtrack play as they did.
- **Tested.** Close to 2,000 automated tests check the rules of the game.

## Not included

- **Multiplayer.** The Multiplayer Game button is on the main menu but disabled. Single-player campaigns, scenarios and
  the tutorials all work.

## Upgrading from OpenGOC

OpenGangsters was called OpenGOC before version 1.0. The new setup upgrades an OpenGOC install in place, removing the old
program, shortcuts and registry entry. The first time OpenGangsters runs, it moves your saves, settings and Hall of Fame
from `%APPDATA%\OpenGOC` to `%APPDATA%\OpenGangsters`.

## Troubleshooting

**The setup can't find my game.** Click *Browse* and pick the folder the game is installed in (the one with the
`Graphics` folder inside it). The setup checks for `Graphics\game.pal`, `locations.tyl` and `locations.dat`.

**I want to use a different copy of the game.** Run the setup again, or edit `installed.ini` in the OpenGangsters install
folder and change the `GameRoot=` line.

**Where are my saves?** Press Win+R and type `%APPDATA%\OpenGangsters`.

## Building from source

Requirements: Visual Studio 2022 or later with *Desktop development with C++* (it includes CMake). The first configure
downloads SDL3 3.4.12 and checks it against a SHA-256 hash.

```
cmake -S . -B build -A x64
cmake --build build --config RelWithDebInfo --parallel
```

- The game is `build\bin\RelWithDebInfo\OpenGangsters.exe`.
- Run from a build tree, it uses the stock GOG.com folder or the folder named in the registry. Pass
  `--game-root <folder>` to use another copy.
- Saves and `settings.ini` go to the folder it is started from.

**Tests:** `build\bin\RelWithDebInfo\goc_tests.exe` (`--filter <text>` runs a subset). Tests that need the original game
files look for them at the `GOC_GAME_ROOT` CMake cache path, and pass without running when the files are not there.

`-DGOC_FETCH_SDL=OFF` with no SDL3 installed builds a headless variant that opens no window (used for tooling).

### Building the setup program

This also needs Inno Setup 6.

```
powershell -ExecutionPolicy Bypass -File installer\build_installer.ps1
```

The script:

1. makes a Release build with the MSVC runtime linked statically (`-DGOC_STATIC_CRT=ON`), so players need no
   Visual C++ redistributable, and with no console window (`-DGOC_GUI_SUBSYSTEM=ON`; started from a terminal, the
   game still prints to it);
2. checks the binaries for runtime DLL dependencies and that the game opens no console;
3. stages the files and writes `dist\OpenGangsters-Setup-<version>.exe`.

The wizard's pictures are `installer/images/*.bmp`, made from `installer/sidepanel.jpg` and `installer/cornerimage.jpg`
by `python installer/make_wizard_images.py` (needs Pillow). Re-run it after changing either picture. The setup and
shortcut icon `installer/icon.ico` is made from `installer/icon.jpg` by `python installer/make_icon.py`.

## Source layout

| Folder | Contents |
|---|---|
| `src/data` | Decoders for the original data formats and tables |
| `src/core` | The simulation: city, economy, orders, combat, police, AI |
| `src/assets` | Loaders for palettes, tiles, sprites, heads and sounds |
| `src/present` | The isometric, rooftop and city-plan views |
| `src/platform` | The SDL3 window, input and audio, and the file system over the original install |
| `src/game` | The application: menus, the management book, the street screen, saves |
| `tests` | The test suite |
| `third_party` | Vendored libsmacker (Smacker video) and dr_mp3 |
| `installer` | The Inno Setup script and its build script |

## Credits and licences

OpenGangsters by KeenAsGreen.

OpenGangsters uses SDL3 (zlib licence), libsmacker (LGPL 2.1 or later) and dr_mp3 (public domain). See
[THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).

*Gangsters: Organised Crime* was made by Hothouse Creations and published by Eidos Interactive in 1998. The game and its
content belong to their respective owners. OpenGangsters is a fan project, not affiliated with or endorsed by them. You
need your own copy of the game to play.
