#pragma once
#include "doc.h"
#include "gfx.h"

enum Ink : uint8_t {
  I_FG, I_MUTED, I_LINK, I_BORDER, I_SOFT, I_CODE_BG, I_STRIPE,
  I_KEYWORD, I_TITLE, I_CONST, I_STRING, I_BUILTIN, I_COMMENT, I_TAG, I_ADD, I_DEL,
  INK_COUNT
};

struct Frag {
  int x, w, h;     // h is used by images only
  uint32_t off, len;
  int link, img;
  int16_t font;
  Ink ink;
  bool code, strike;
  uint32_t alt, alt_len;  // the part of the alt text to draw, for a picture that did not load
};

struct Line {
  int y, h, base;
  uint32_t frag0, frag1;
  int box;
};

enum DecoKind : uint8_t { D_FILL, D_ROUND, D_DISC, D_RING, D_SQUARE, D_CHECK, D_NUMBER, D_PILL };

struct Deco {
  DecoKind kind;
  Ink fill, border;
  int x, y, w, h;
  int arg;   // corner radius, border width, list number, or checked state
  int font;
  int box;
};

// A block wider than the column. It scrolls sideways on its own.
struct Box {
  int x, y, w, h;
  int content, scroll;
  int node;
};

// One top-level block: the unit skipped when it is off screen.
struct Chunk {
  int y0, y1;
  bool heading;
  uint32_t line0, line1, deco0, deco1;
};

struct Layout {
  std::vector<Frag> frags;
  std::vector<Line> lines;
  std::vector<Deco> decos;
  std::vector<Box> boxes;
  std::vector<Chunk> chunks;
  int height = 0;
  Deco pill{};
  bool has_pill = false;
};

struct LayoutParams {
  int x, width, top, bottom;
  float scale;        // display scale times zoom
  bool front_open;
  bool paper = false;  // nothing scrolls on paper, so long code lines wrap and tables shrink
};

Layout layout(const Doc& doc, const std::vector<Image>& images, const LayoutParams& p);
