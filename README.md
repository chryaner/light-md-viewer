# <img src="docs/icon.png" width="26" align="top"> Light MD Viewer

A read-only Markdown viewer for Windows and Linux.

![demo](docs/demo.gif)

## Features

- **Opens instantly.** On Windows the document is on screen about 0.03 s after you double-click it,
  on Linux in about 0.1 s.
- **Tiny.** One 0.6 MB program and about 9 MB of memory. No runtime, no browser inside.
- **Search** with `Ctrl+F`: live match count, `Enter` and `Shift+Enter` to step through.
- **Reading width** from the toolbar: Narrow, Default, Wide or Full.
- **Reloads as you write.** Leave it open beside your editor and every save appears by itself. The
  page stays where you are reading, and a short note says whether the change is above or below.
- **Outline sidebar** that follows the section you are reading.
- Code highlighting with a copy button, light and dark, tables, task lists, print and PDF export.
  Each file reopens where you stopped reading.

Reads `.md`, `.markdown` and `.txt`. No editing, no tabs, no plugins, no network.

![screenshot](docs/screenshot.png)

That is [`sample.md`](sample.md) from this repository.

## Install

From the [Releases page](https://github.com/chryaner/light-md-viewer/releases):

- **Windows:** `...-windows-setup.exe` installs for your user, without administrator rights, and
  adds the viewer to "Open with" for `.md` files. `...-windows-portable.exe` is the program alone,
  to run from anywhere.
- **Linux:** unpack the `.tar.gz` and run it. **Add to "Open with"** is in the `...` menu.

The Linux build needs X11 or XWayland, Cairo and Pango, which desktop distributions already have.

The files are not code-signed, so Windows SmartScreen warns about an unknown publisher.
[SECURITY.md](SECURITY.md) has the commands to check a download.

## Shortcuts

| Key                          | Does                |
| ---------------------------- | ------------------- |
| `Ctrl+O`                     | Open a file         |
| `Ctrl+F`                     | Find                |
| `Ctrl+Shift+O`               | Toggle the outline  |
| `Alt+Left`, `Alt+Right`      | Back, forward       |
| `F5`                         | Reload              |
| `Ctrl+P`                     | Print               |
| `Ctrl+=`, `Ctrl+-`, `Ctrl+0` | Zoom in, out, reset |
| `F10`                        | Menu                |

## Speed

Launch to document on screen, warm, same machine (Windows 11).

| Program                         | Warm launch |
| ------------------------------- | ----------- |
| **Light MD Viewer**             | 0.03 s      |
| Sublime Text                    | 0.12 s      |
| Light MD Viewer 0.1, Electron   | 0.24 s      |
| Notepad                         | 0.40 s      |
| VS Code                         | 0.72 s      |

`light-md-viewer file.md --smoke` prints the time on yours.

## Build

```
cmake -S . -B out
cmake --build out --config Release
```

C++17 and nothing to download. The one library, [MD4C](https://github.com/mity/md4c), is in
`third_party`. [CONTRIBUTING.md](CONTRIBUTING.md) has the packages Linux needs, and
[docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) shows how it fits together.

MIT. See [LICENSE](LICENSE).
