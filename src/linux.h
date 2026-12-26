#pragma once
#include <cairo.h>

#include "gfx.h"

struct CairoCanvas : Canvas {
  cairo_surface_t* surface = nullptr;
  cairo_t* cr = nullptr;
  int w = 0, h = 0;

  ~CairoCanvas() override;
  void size(int width, int height);
  void attach(cairo_surface_t* target);  // takes over the surface

  void fill(int x, int y, int w, int h, Color c) override;
  void round(int x, int y, int w, int h, int r, Color fill, Color border) override;
  void text(int font, int x, int baseline, const char* s, size_t n, Color c) override;
  void image(const Image& img, int x, int y, int w, int h) override;
  void clip(int x, int y, int w, int h) override;
  void unclip() override;
};
