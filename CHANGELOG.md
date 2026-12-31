# Changelog

All notable changes to this project are documented in this file.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/), and this project
adheres to [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

## [Unreleased]

### Added

- The author in the About box.

## [0.2.0] - 2026-12-29

Rewritten in C++. The viewer no longer contains a browser.

### Added

- Linux.
- Selecting text across the document, with double-click for a word and triple-click for a paragraph.
- Back and forward through linked documents: `Alt+Left`, `Alt+Right`, or the side mouse buttons.
- `--pdf out.pdf` on the command line.
- A short "Updated" note when the open file changes, which says if the change is above or below.
- Files in UTF-16 and Latin-1 are read correctly.

### Changed

- Starts in about 0.03 s instead of 0.24 s, uses about 9 MB of memory, and the download is 0.3 MB
  for the installer or 0.6 MB for the program alone, instead of 95 MB.
- The installer removes version 0.1 and adds the viewer to "Open with".
- The menu bar is now the "..." button in the toolbar. `F10` opens it.
- Each file opens in its own window.
- Settings moved to `settings.txt`. Settings from earlier versions are not carried over.
- The icon is the M and arrow again.
- Reloading keeps the text you are reading in place when lines are added above it. It also works for
  files in WSL, on network drives, behind links, and while another program holds the file.

### Removed

- SVG pictures on Windows, animated GIFs (the first frame is shown), and HTML beyond common tags.
- Screen reader support, which came with the browser.

## [0.1.2] - 2026-08-07

### Changed

- New icon: a heading and lines of body text, which is what the app puts on screen. It replaces
  the M and arrow, and needs no letterform to read at 16 px.

## [0.1.1] - 2026-08-05

### Added

- An application icon, shown on the executables, the installer, the window and associated
  Markdown files. Sizes up to 32 px use a simplified glyph so it still reads in the taskbar.
  `npm run icon` rebuilds `build/icon.ico` from the SVGs beside it.

## [0.1.0] - 2026-08-04

First release.

### Added

- Read-only Markdown viewer for Windows. Opens a file passed on the command line, associated with
  `.md` and `.markdown`, chosen with `Ctrl+O`, or dropped on the window. Reads `.md`, `.markdown`
  and `.txt`.
- GitHub Flavored Markdown rendering with marked, sanitised with DOMPurify.
- Reloads when the open file changes on disk, at the same scroll position.
- Find in page (`Ctrl+F`) with a match counter, Enter and Shift+Enter to step, Escape to close.
- Outline sidebar (`Ctrl+Shift+O`) with the section being read highlighted as the page scrolls.
- Syntax highlighting for fenced code blocks, with a copy button on each. highlight.js loads after
  the first paint and only for documents that contain code.
- Content width control in the toolbar: Narrow, Default, Wide, Full.
- Zoom with the View menu, `Ctrl+=` / `Ctrl+-` / `Ctrl+0`, or `Ctrl` and the mouse wheel.
- Theme following the Windows setting, or forced to Light or Dark from View > Theme.
- Print (`Ctrl+P`) and Export as PDF. The toolbar, find bar, outline and copy buttons are left off
  the page.
- File > Open Recent, the last ten files, and the Windows jump list.
- File > Windows Integration to register the app as an "Open with" handler for `.md` and
  `.markdown`, writing only under `HKEY_CURRENT_USER`. Mainly for the portable build.
- YAML front matter shown as a collapsed block of raw text.
- Window size and position, theme, content width, outline state and the reading position of each
  file are remembered between runs.
- Single instance: opening a second file reuses the existing window.
- Windows installer and portable executable, built in GitHub Actions and published with SHA-256
  sums, a virus scan report and a build provenance attestation.

[unreleased]: https://github.com/chryaner/light-md-viewer/compare/v0.2.0...HEAD
[0.2.0]: https://github.com/chryaner/light-md-viewer/compare/v0.1.2...v0.2.0
[0.1.2]: https://github.com/chryaner/light-md-viewer/compare/v0.1.1...v0.1.2
[0.1.1]: https://github.com/chryaner/light-md-viewer/compare/v0.1.0...v0.1.1
[0.1.0]: https://github.com/chryaner/light-md-viewer/releases/tag/v0.1.0
