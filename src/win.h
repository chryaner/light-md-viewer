#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#define WIN32_LEAN_AND_MEAN
#define UNICODE
#define _UNICODE
#include <windows.h>

#include "gfx.h"

std::wstring wide(const char* s, size_t n);
inline std::wstring wide(const std::string& s) { return wide(s.data(), s.size()); }
std::string narrow(const wchar_t* s);

// Draws into a 32-bit bitmap, or with `bits` null straight to a printer.
struct WinCanvas : Canvas {
  HDC dc = nullptr;
  uint32_t* bits = nullptr;
  HBITMAP bmp = nullptr;
  int w = 0, h = 0;
  RECT area{};

  ~WinCanvas() override;
  void size(int width, int height);
  void printer(HDC printer_dc, int width, int height);

  void fill(int x, int y, int w, int h, Color c) override;
  void round(int x, int y, int w, int h, int r, Color fill, Color border) override;
  void text(int font, int x, int baseline, const char* s, size_t n, Color c) override;
  void image(const Image& img, int x, int y, int w, int h) override;
  void clip(int x, int y, int w, int h) override;
  void unclip() override;

 private:
  void blend(const uint32_t* src, int x, int y, int w, int h);
  void shape(int x, int y, int w, int h, int r, Color c);
};
