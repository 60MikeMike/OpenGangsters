# OpenGangsters

OpenGangsters is a reimplementation of *Gangsters: Organised Crime* (Hothouse Creations, 1998) for modern 64-bit Windows,
written in C++20 on SDL3. It aims to play exactly like the original.

OpenGangsters ships no game content. It reads the art, sound, music, video and scenarios from your own installed copy of
the original game (the GOG.com release or the CD version).

## Installing

Run `OpenGangsters-Setup-<version>.exe`. The setup asks where *Gangsters: Organised Crime* is installed and fills in the
folder for you when it can find it: GOG.com's registry entries, the original game's own registry key, or the usual
install folders. It then checks that the folder holds the game's files and installs OpenGangsters to Program Files.

- Your saves, settings and Hall of Fame are kept in `%APPDATA%\OpenGangsters`, so they survive reinstalls and upgrades.
  Uninstalling asks whether to delete them too (the default keeps them).
- The original game's folder is only read, never written to.
- To point OpenGangsters at a different copy of the game, run the setup again, or edit `installed.ini` in the OpenGangsters
  install folder (`GameRoot=<folder>`).

## Building from source

Requirements: Visual Studio 2022 or later (Desktop development with C++, which includes CMake). The first configure
downloads SDL3 3.4.12 (checked against a SHA-256 hash).

```
cmake -S . -B build -A x64
cmake --build build --config RelWithDebInfo --parallel
```

- The game is `build\bin\RelWithDebInfo\OpenGangsters.exe`.
- When it runs from a build tree it uses the stock GOG.com folder, or the folder named by the registry. Pass
  `--game-root <folder>` to use another copy.
- Saves and `settings.ini` go to the folder it is started from.

Tests: `build\bin\RelWithDebInfo\goc_tests.exe` (`--filter <text>` runs a subset). Tests that need the original game
files look for them in the `GOC_GAME_ROOT` CMake cache path and pass without running when the files are not there.

`-DGOC_FETCH_SDL=OFF` with no SDL3 installed builds a headless variant that opens no window (used for tooling).

## Building the setup program

Also needs Inno Setup 6.

```
powershell -ExecutionPolicy Bypass -File installer\build_installer.ps1
```

The script:
1. makes a Release build with the MSVC runtime linked statically (`-DGOC_STATIC_CRT=ON`), so players need no
   Visual C++ redistributable;
2. checks the binaries for runtime DLL dependencies;
3. stages the files and writes `dist\OpenGangsters-Setup-<version>.exe`.

The wizard's pictures are `installer/images/*.bmp`, made from `installer/sidepanel.jpg` and `installer/cornerimage.jpg`
by `python installer/make_wizard_images.py` (needs Pillow). Re-run it after changing either picture. The setup and
shortcut icon `installer/icon.ico` is made from `installer/icon.jpg` by `python installer/make_icon.py`.

## Layout

| Folder | Contents |
|---|---|
| `src/data` | Decoders for the original data formats and tables |
| `src/core` | The simulation: city, economy, orders, combat, police, AI |
| `src/assets` | Loaders for palettes, tiles, sprites, heads, sounds |
| `src/present` | Isometric, rooftop and city-plan views |
| `src/platform` | SDL3 window, input, audio, and the file system over the original install |
| `src/game` | The application: menus, the management book, the street screen, saves |
| `tests` | The test suite |
| `third_party` | Vendored libsmacker (Smacker video) and dr_mp3 |
| `installer` | The Inno Setup script and its build script |

## Licences

See [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md). *Gangsters: Organised Crime* and its content belong to their
respective owners; you need your own copy to play.
