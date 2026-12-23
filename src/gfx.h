#pragma once
#include <cstdint>
#include <string>

// What a platform has to draw with. Text is UTF-8 and measured in whole pixels, and widths add up:
// width(a + b) == width(a) + width(b) for ordinary text, which layout relies on.

using Color = uint32_t;  // 0xRRGGBB
constexpr Color NO_COLOR = 0xFFFFFFFF;

struct Image {
  int w = 0, h = 0;    // of the file
  int64_t pixels = 0;  // kept in memory
  void* handle = nullptr;
};

struct FontMetrics { int ascent, descent; };

int font_get(bool mono, bool bold, bool italic, int px);
FontMetrics font_metrics(int font);
int text_width(int font, const char* s, size_t n);

// Pictures are kept with a short side of at most this, which is wider than a column of text.
constexpr int IMAGE_SIDE = 1600;

bool image_load(const std::string& path, Image& out);
void image_free(Image& img);

struct Canvas {
  virtual ~Canvas() = default;
  virtual void fill(int x, int y, int w, int h, Color c) = 0;
  virtual void round(int x, int y, int w, int h, int r, Color fill, Color border) = 0;
  virtual void text(int font, int x, int baseline, const char* s, size_t n, Color c) = 0;
  virtual void image(const Image& img, int x, int y, int w, int h) = 0;
  virtual void clip(int x, int y, int w, int h) = 0;  // replaces the current clip
  virtual void unclip() = 0;
};
