# Contributing

C++17, no dependencies beyond the operating system. Please keep it that way.

## Build

Windows needs Visual Studio 2022 or its Build Tools:

```
cmake -S . -B out -A x64
cmake --build out --config Release --target light-md-viewer tests
```

The installer needs [NSIS](https://nsis.sourceforge.io) 3:

```
makensis /DVERSION=0.2.0 /DEXE=C:\full\path\light-md-viewer.exe /DOUT=C:\full\path\setup.exe res/setup.nsi
```

Linux needs a compiler, CMake and three development packages:

```
sudo apt install g++ cmake pkg-config libx11-dev libcairo2-dev libpango1.0-dev
cmake -S . -B out
cmake --build out --target light-md-viewer tests
```

## Test

| Command                               | Does                                                  |
| ------------------------------------- | ----------------------------------------------------- |
| `tests`                               | Unit tests.                                           |
| `tests --shot in.md out.bmp 900 700`  | Draws the app to a file, without opening a window.    |
| `tests --bench in.md`                 | Times parsing, layout and scrolling.                  |
| `tests/fuzz.sh`                       | Damaged documents under ASan and UBSan. Linux.        |
| `light-md-viewer in.md --smoke`       | Opens a window, draws once, prints the time, exits.   |

`tests` is in `out/Release` on Windows and `out` on Linux. `--shot` writes `.png` there and takes
actions such as `outline`, `find:word` and `theme:2` after the size.

## Pull requests

- Run the tests. CI runs them on both systems, plus the fuzzer.
- One change per PR. Most of this is visual, so attach a `--shot`.
- Add a `CHANGELOG.md` line for anything a user would notice.

## Scope

A read-only viewer for one file. Editing, tabs, a file tree, plugins and the network are out. Open
an issue before building something large.
