# Architecture

C++17, about 3,000 lines. The viewer draws its own window: there is no browser engine and no UI
toolkit in it. The one library compiled in is [MD4C](https://github.com/mity/md4c), a CommonMark
parser in two C files.

## Files

| File                          | What it is for                                                                      |
| ----------------------------- | ----------------------------------------------------------------------------------- |
| `src/doc.*`                   | Markdown and the common HTML tags to a tree of blocks over one UTF-8 string.        |
| `src/highlight.cpp`           | One small lexer that colours code in about 30 languages.                            |
| `src/layout.*`                | The tree to positioned text, boxes and rules for a given width and scale.           |
| `src/app.*`                   | Everything the user can do: scrolling, find, selection, outline, menu, painting.    |
| `src/settings.cpp`            | `settings.txt`: theme, width, zoom, window, recent files, reading positions.        |
| `src/util.*`                  | UTF-8, case folding, search, and `resolve_local`, which decides what may be opened. |
| `src/gfx.h`                   | What a platform must provide to draw: fonts, text widths, images, a canvas.         |
| `src/gfx_win.cpp`, `main_win.cpp`     | Windows: GDI, Win32.                                                        |
| `src/gfx_linux.cpp`, `main_linux.cpp` | Linux: Cairo and Pango, Xlib.                                               |
| `tests/tests.cpp`             | Unit tests, headless screenshots, benchmarks, fuzzing.                              |

`app`, `layout` and `doc` contain no operating system calls. `app.h` lists what they need from one
in `namespace host`. A new platform is those functions plus `gfx.h`.

## From disk to screen

`App::open` reads the file, `parse` builds a `Doc`, `layout` turns it into lines and fragments, and
`paint_doc` draws the ones in view. All of it happens before the window is shown, so the first
thing on screen is the document. Find, selection and anchors are byte offsets into `Doc::text`.

Pictures load after that first paint. A folder watch starts at the same time, and a change to the
file runs the same path again without moving the scroll position.

## Why it starts fast

- Nothing is loaded that the document does not need. Direct2D is for colour emoji, WIC and
  gdk-pixbuf for pictures, the shell and dialog libraries for when they are used.
- Text is measured from a table of character widths on Windows and a cache of words on Linux.
- The Windows opening animation is switched off for the first half second. It lasts longer than
  starting does.

A 1.6 MB file takes about 30 ms to parse and 10 ms to lay out.

## Rules a change must not break

- No network. Links to `http` and `https` go to the browser and every other scheme is ignored.
- A document can only name files through `resolve_local`. It refuses UNC paths, because opening one
  sends the reader's Windows login to whoever owns the server.
- Only `.md` and `.markdown` links open in the viewer. Nothing in a document can start a program.
- Other programs are started with an argument list, never through a shell.
- Input is hostile. Run `tests/fuzz.sh` after touching the parser or layout.
