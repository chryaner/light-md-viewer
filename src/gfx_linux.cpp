#include "linux.h"

#include <dlfcn.h>
#include <sys/stat.h>
#include <pango/pangocairo.h>

#include <algorithm>
#include <unordered_map>
#include <vector>

// ---------------------------------------------------------------- fonts

namespace {

struct Font {
  int key;
  PangoLayout* layout;
  FontMetrics m;
  std::unordered_map<std::string, int> widths;
};

std::vector<Font> fonts;

PangoContext* context() {
  static PangoContext* ctx = nullptr;
  if (!ctx) {
    ctx = pango_font_map_create_context(pango_cairo_font_map_get_default());
    cairo_font_options_t* o = cairo_font_options_create();
    // Whole-pixel advances, so the widths of two words add up to the width of both.
    cairo_font_options_set_hint_metrics(o, CAIRO_HINT_METRICS_ON);
    cairo_font_options_set_hint_style(o, CAIRO_HINT_STYLE_SLIGHT);
    cairo_font_options_set_antialias(o, CAIRO_ANTIALIAS_GRAY);
    pango_cairo_context_set_font_options(ctx, o);
    pango_cairo_context_set_resolution(ctx, 96);
    pango_context_set_round_glyph_positions(ctx, TRUE);
    cairo_font_options_destroy(o);
  }
  return ctx;
}

}  // namespace

int font_get(bool mono, bool bold, bool italic, int px) {
  int key = px << 3 | mono << 2 | bold << 1 | (int)italic;
  for (size_t i = 0; i < fonts.size(); i++) if (fonts[i].key == key) return (int)i;
  PangoFontDescription* d = pango_font_description_new();
  pango_font_description_set_family_static(d, mono ? "monospace" : "sans-serif");
  pango_font_description_set_absolute_size(d, (double)px * PANGO_SCALE);
  pango_font_description_set_weight(d, bold ? PANGO_WEIGHT_SEMIBOLD : PANGO_WEIGHT_NORMAL);
  pango_font_description_set_style(d, italic ? PANGO_STYLE_ITALIC : PANGO_STYLE_NORMAL);
  Font f{key, pango_layout_new(context()), {}, {}};
  pango_layout_set_font_description(f.layout, d);
  pango_layout_set_single_paragraph_mode(f.layout, TRUE);
  PangoFontMetrics* m = pango_context_get_metrics(context(), d, nullptr);
  f.m = {PANGO_PIXELS_CEIL(pango_font_metrics_get_ascent(m)), PANGO_PIXELS_CEIL(pango_font_metrics_get_descent(m))};
  pango_font_metrics_unref(m);
  pango_font_description_free(d);
  fonts.push_back(std::move(f));
  return (int)fonts.size() - 1;
}

FontMetrics font_metrics(int font) { return fonts[font].m; }

int text_width(int font, const char* s, size_t n) {
  if (!n) return 0;
  Font& f = fonts[font];
  std::string key(s, n);
  auto it = f.widths.find(key);
  if (it != f.widths.end()) return it->second;
  int w = 0;
  pango_layout_set_text(f.layout, s, (int)n);
  pango_layout_get_pixel_size(f.layout, &w, nullptr);
  if (f.widths.size() > 100000) f.widths.clear();
  if (n <= 64) f.widths.emplace(std::move(key), w);
  return w;
}

// ---------------------------------------------------------------- canvas

CairoCanvas::~CairoCanvas() {
  if (cr) cairo_destroy(cr);
  if (surface) cairo_surface_destroy(surface);
}

void CairoCanvas::attach(cairo_surface_t* s) {
  if (cr) cairo_destroy(cr);
  if (surface) cairo_surface_destroy(surface);
  surface = s;
  cr = cairo_create(s);
}

void CairoCanvas::size(int width, int height) {
  if (surface && w == width && h == height) return;
  w = width;
  h = height;
  attach(cairo_image_surface_create(CAIRO_FORMAT_RGB24, w, h));
}

static void ink(cairo_t* cr, Color c) { cairo_set_source_rgb(cr, (c >> 16 & 255) / 255.0, (c >> 8 & 255) / 255.0, (c & 255) / 255.0); }

void CairoCanvas::fill(int x, int y, int fw, int fh, Color c) {
  if (fw <= 0 || fh <= 0) return;
  ink(cr, c);
  cairo_rectangle(cr, x, y, fw, fh);
  cairo_fill(cr);
}

static void path(cairo_t* cr, double x, double y, double w, double h, double r) {
  r = std::max(0.0, std::min(r, std::min(w, h) / 2));
  const double q = 1.5707963267948966;
  cairo_new_path(cr);
  cairo_arc(cr, x + w - r, y + r, r, -q, 0);
  cairo_arc(cr, x + w - r, y + h - r, r, 0, q);
  cairo_arc(cr, x + r, y + h - r, r, q, 2 * q);
  cairo_arc(cr, x + r, y + r, r, 2 * q, 3 * q);
  cairo_close_path(cr);
}

void CairoCanvas::round(int x, int y, int rw, int rh, int r, Color fc, Color border) {
  if (rw <= 0 || rh <= 0) return;
  ink(cr, fc);
  path(cr, x, y, rw, rh, r);
  cairo_fill(cr);
  if (border == NO_COLOR) return;
  ink(cr, border);
  cairo_set_line_width(cr, 1);
  path(cr, x + 0.5, y + 0.5, rw - 1, rh - 1, r - 0.5);
  cairo_stroke(cr);
}

void CairoCanvas::text(int font, int x, int baseline, const char* s, size_t n, Color c) {
  if (!n) return;
  PangoLayout* l = fonts[font].layout;
  pango_layout_set_text(l, s, (int)n);
  ink(cr, c);
  cairo_move_to(cr, x, baseline);
  pango_cairo_show_layout_line(cr, pango_layout_get_line_readonly(l, 0));
}

void CairoCanvas::clip(int x, int y, int cw, int ch) {
  cairo_reset_clip(cr);
  cairo_rectangle(cr, x, y, cw, ch);
  cairo_clip(cr);
}

void CairoCanvas::unclip() { cairo_reset_clip(cr); }

void CairoCanvas::image(const Image& img, int x, int y, int iw, int ih) {
  cairo_save(cr);
  cairo_translate(cr, x, y);
  auto* s = (cairo_surface_t*)img.handle;
  cairo_scale(cr, (double)iw / cairo_image_surface_get_width(s), (double)ih / cairo_image_surface_get_height(s));
  cairo_set_source_surface(cr, s, 0, 0);
  cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_GOOD);
  cairo_paint(cr);
  cairo_restore(cr);
}

// ---------------------------------------------------------------- images

// gdk-pixbuf reads every format the desktop knows. It is opened by name when a document has a
// picture, so neither building nor starting the viewer needs it.
namespace {
struct Pixbuf {
  void* (*info)(const char*, int*, int*);
  void* (*load)(const char*, void**);
  void* (*load_scaled)(const char*, int, int, int, void**);
  int (*width)(void*), (*height)(void*), (*stride)(void*), (*channels)(void*);
  const unsigned char* (*pixels)(void*);
  void* (*upright)(void*);
  bool ok = false;
  Pixbuf() {
    void* lib = dlopen("libgdk_pixbuf-2.0.so.0", RTLD_LAZY);
    if (!lib) return;
    auto get = [&](auto& f, const char* name) { f = reinterpret_cast<std::remove_reference_t<decltype(f)>>(dlsym(lib, name)); return f != nullptr; };
    ok = get(info, "gdk_pixbuf_get_file_info") && get(load, "gdk_pixbuf_new_from_file") &&
         get(load_scaled, "gdk_pixbuf_new_from_file_at_scale") && get(width, "gdk_pixbuf_get_width") &&
         get(height, "gdk_pixbuf_get_height") && get(stride, "gdk_pixbuf_get_rowstride") && get(channels, "gdk_pixbuf_get_n_channels") &&
         get(pixels, "gdk_pixbuf_get_pixels") && get(upright, "gdk_pixbuf_apply_embedded_orientation");
  }
};
}  // namespace

bool image_load(const std::string& file, Image& out) {
  static Pixbuf lib;
  int w = 0, h = 0;
  struct stat st;
  if (stat(file.c_str(), &st) || !S_ISREG(st.st_mode)) return false;  // reading a pipe would never end
  if (!lib.ok || !lib.info(file.c_str(), &w, &h) || w <= 0 || h <= 0 || (int64_t)w * h > 100000000) return false;
  int side = std::min(w, h), full_w = w, full_h = h;
  void* pb = side <= IMAGE_SIDE ? lib.load(file.c_str(), nullptr)
           : lib.load_scaled(file.c_str(), (int)((int64_t)w * IMAGE_SIDE / side), (int)((int64_t)h * IMAGE_SIDE / side), 0, nullptr);
  if (!pb) return false;
  w = lib.width(pb);
  if (void* turned = lib.upright(pb)) {
    g_object_unref(pb);
    pb = turned;
  }
  if (lib.width(pb) != w) std::swap(full_w, full_h);
  w = lib.width(pb);
  h = lib.height(pb);
  int stride = lib.stride(pb), ch = lib.channels(pb);
  const unsigned char* src = lib.pixels(pb);
  cairo_surface_t* s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h);
  bool ok = cairo_surface_status(s) == CAIRO_STATUS_SUCCESS;
  if (ok) {
    cairo_surface_flush(s);
    unsigned char* dst = cairo_image_surface_get_data(s);
    int ds = cairo_image_surface_get_stride(s);
    for (int y = 0; y < h; y++) {
      const unsigned char* p = src + (size_t)y * stride;
      auto* d = (uint32_t*)(dst + (size_t)y * ds);
      for (int x = 0; x < w; x++, p += ch) {
        uint32_t a = ch == 4 ? p[3] : 255;
        d[x] = a << 24 | p[0] * a / 255 << 16 | p[1] * a / 255 << 8 | p[2] * a / 255;
      }
    }
    cairo_surface_mark_dirty(s);
    out = {full_w, full_h, (int64_t)w * h, s};
  } else {
    cairo_surface_destroy(s);
  }
  g_object_unref(pb);
  return ok;
}

void image_free(Image& img) {
  if (img.handle) cairo_surface_destroy((cairo_surface_t*)img.handle);
  img = {};
}
