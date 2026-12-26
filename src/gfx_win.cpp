#include "win.h"

#include <d2d1.h>
#include <dwrite.h>
#include <wincodec.h>

#include <algorithm>
#include <cmath>
#include <vector>

#include "util.h"

std::wstring wide(const char* s, size_t n) {
  std::wstring w(n, 0);
  w.resize(n ? MultiByteToWideChar(CP_UTF8, 0, s, (int)n, &w[0], (int)n) : 0);
  return w;
}

std::string narrow(const wchar_t* s) {
  int n = WideCharToMultiByte(CP_UTF8, 0, s, -1, nullptr, 0, nullptr, nullptr);
  std::string out(n > 0 ? n - 1 : 0, 0);
  if (n > 1) WideCharToMultiByte(CP_UTF8, 0, s, -1, &out[0], n, nullptr, nullptr);
  return out;
}

static COLORREF ref(Color c) { return RGB(c >> 16 & 255, c >> 8 & 255, c & 255); }

// ---------------------------------------------------------------- fonts

namespace {

struct Font {
  int key;
  HFONT h, emoji = nullptr;
  int px, emoji_w = 0;
  FontMetrics m;
  int adv[128];
};

std::vector<Font> fonts;
HDC measure = nullptr;
HFONT selected = nullptr;

void use(HFONT f) { if (f != selected) { SelectObject(measure, f); selected = f; } }

HFONT make(const wchar_t* face, int px, int weight, bool italic) {
  // ClearType smooths only sideways, which leaves steps on the curves of large type.
  return CreateFontW(-px, 0, 0, 0, weight, italic, 0, 0, DEFAULT_CHARSET, OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS,
                     px > 26 ? ANTIALIASED_QUALITY : CLEARTYPE_QUALITY, FF_DONTCARE, face);
}

const wchar_t* mono_face() {
  static const wchar_t* face = nullptr;
  if (!face) {
    HFONT f = make(L"Cascadia Mono", 16, FW_NORMAL, false);
    wchar_t got[LF_FACESIZE] = L"";
    use(f);
    GetTextFaceW(measure, LF_FACESIZE, got);
    use((HFONT)GetStockObject(SYSTEM_FONT));
    DeleteObject(f);
    face = lstrcmpiW(got, L"Cascadia Mono") ? L"Consolas" : L"Cascadia Mono";
  }
  return face;
}

// Characters that are drawn in colour by default. Others need U+FE0F behind them.
bool emoji_default(uint32_t c) {
  if (c >= 0x1F000) return c < 0x20000;
  if (c < 0x231A || c > 0x2B55) return false;
  static const uint16_t list[][2] = {
    {0x231A, 0x231B}, {0x23E9, 0x23EC}, {0x23F0, 0x23F0}, {0x23F3, 0x23F3}, {0x25FD, 0x25FE}, {0x2614, 0x2615}, {0x2648, 0x2653},
    {0x267F, 0x267F}, {0x2693, 0x2693}, {0x26A1, 0x26A1}, {0x26AA, 0x26AB}, {0x26BD, 0x26BE}, {0x26C4, 0x26C5}, {0x26CE, 0x26CE},
    {0x26D4, 0x26D4}, {0x26EA, 0x26EA}, {0x26F2, 0x26F3}, {0x26F5, 0x26F5}, {0x26FA, 0x26FA}, {0x26FD, 0x26FD}, {0x2705, 0x2705},
    {0x270A, 0x270B}, {0x2728, 0x2728}, {0x274C, 0x274C}, {0x274E, 0x274E}, {0x2753, 0x2755}, {0x2757, 0x2757}, {0x2795, 0x2797},
    {0x27B0, 0x27B0}, {0x27BF, 0x27BF}, {0x2B1B, 0x2B1C}, {0x2B50, 0x2B50}, {0x2B55, 0x2B55}};
  for (auto& r : list) if (c >= r[0] && c <= r[1]) return true;
  return false;
}

// If an emoji starts at p, returns the end of its whole cluster; otherwise p.
const char* emoji_end(const char* p, const char* end) {
  const char* q = p;
  uint32_t c = utf8_next(q, end);
  const char* r = q;
  uint32_t next = q < end ? utf8_next(r, end) : 0;
  if (!(emoji_default(c) || (next == 0xFE0F && c > 0xA0))) return p;
  if (c >= 0x1F1E6 && c <= 0x1F1FF) return next >= 0x1F1E6 && next <= 0x1F1FF ? r : q;
  while (q < end) {
    r = q;
    next = utf8_next(r, end);
    if (next == 0xFE0F || next == 0x20E3 || (next >= 0x1F3FB && next <= 0x1F3FF)) q = r;
    else if (next == 0x200D && r < end) { utf8_next(r, end); q = r; }
    else break;
  }
  return q;
}

HFONT emoji_font(Font& f) {
  if (!f.emoji) {
    f.emoji = make(L"Segoe UI Emoji", f.px, FW_NORMAL, false);
    SIZE s;
    use(f.emoji);
    GetTextExtentPoint32W(measure, L"\xD83D\xDE00", 2, &s);
    f.emoji_w = s.cx;
  }
  return f.emoji;
}

// Calls fn(begin, end, is_emoji) for each stretch of the string.
template <class F> void segments(const char* s, const char* end, F fn) {
  const char *start = s, *p = s;
  while (p < end) {
    if ((unsigned char)*p < 0xC2) { p++; continue; }
    const char* e = emoji_end(p, end);
    if (e == p) { utf8_next(p, end); continue; }
    if (p > start) fn(start, p, false);
    fn(p, e, true);
    start = p = e;
  }
  if (end > start) fn(start, end, false);
}

bool ascii(const char* s, size_t n) {
  for (size_t i = 0; i < n; i++) if (s[i] & 0x80) return false;
  return true;
}

}  // namespace

int font_get(bool mono, bool bold, bool italic, int px) {
  int key = px << 3 | mono << 2 | bold << 1 | (int)italic;
  for (size_t i = 0; i < fonts.size(); i++) if (fonts[i].key == key) return (int)i;
  if (!measure) measure = CreateCompatibleDC(nullptr);
  Font f{key};
  f.px = px;
  f.h = make(mono ? mono_face() : bold && !italic ? L"Segoe UI Semibold" : L"Segoe UI", px, bold ? FW_SEMIBOLD : FW_NORMAL, italic);
  use(f.h);
  TEXTMETRICW tm;
  GetTextMetricsW(measure, &tm);
  f.m = {tm.tmAscent, tm.tmDescent};
  GetCharWidth32W(measure, 0, 127, f.adv);
  fonts.push_back(f);
  return (int)fonts.size() - 1;
}

FontMetrics font_metrics(int font) { return fonts[font].m; }

int text_width(int font, const char* s, size_t n) {
  Font& f = fonts[font];
  int w = 0;
  size_t i = 0;
  for (; i < n && !(s[i] & 0x80); i++) w += f.adv[(int)s[i]];
  if (i == n) return w;
  w = 0;
  segments(s, s + n, [&](const char* a, const char* b, bool emoji) {
    if (emoji) { emoji_font(f); w += f.emoji_w; return; }
    std::wstring u = wide(a, b - a);
    SIZE z;
    use(f.h);
    if (GetTextExtentPoint32W(measure, u.data(), (int)u.size(), &z)) w += z.cx;
  });
  return w;
}

// ---------------------------------------------------------------- canvas

WinCanvas::~WinCanvas() {
  if (bmp) { DeleteDC(dc); DeleteObject(bmp); }
}

void WinCanvas::size(int width, int height) {
  if (bmp && w == width && h == height) return;
  if (bmp) { DeleteDC(dc); DeleteObject(bmp); }
  w = std::max(1, width);
  h = std::max(1, height);
  BITMAPINFO bi = {};
  bi.bmiHeader = {sizeof(BITMAPINFOHEADER), w, -h, 1, 32, BI_RGB};
  bmp = CreateDIBSection(nullptr, &bi, DIB_RGB_COLORS, (void**)&bits, nullptr, 0);
  dc = CreateCompatibleDC(nullptr);
  SelectObject(dc, bmp);
  SetBkMode(dc, TRANSPARENT);
  SetTextAlign(dc, TA_BASELINE);
  area = {0, 0, w, h};
}

void WinCanvas::printer(HDC p, int width, int height) {
  dc = p;
  w = width;
  h = height;
  SetBkMode(dc, TRANSPARENT);
  SetTextAlign(dc, TA_BASELINE);
  area = {0, 0, w, h};
}

void WinCanvas::clip(int x, int y, int cw, int ch) {
  area = {std::max(0, x), std::max(0, y), std::min(w, x + cw), std::min(h, y + ch)};
  if (area.right < area.left) area.right = area.left;
  if (area.bottom < area.top) area.bottom = area.top;
  HRGN r = CreateRectRgnIndirect(&area);
  if (!bits) {
    POINT o;
    GetViewportOrgEx(dc, &o);
    OffsetRgn(r, o.x, o.y);
  }
  SelectClipRgn(dc, r);
  DeleteObject(r);
}

void WinCanvas::unclip() {
  area = {0, 0, w, h};
  SelectClipRgn(dc, nullptr);
}

void WinCanvas::fill(int x, int y, int fw, int fh, Color c) {
  if (!bits) {
    RECT r = {x, y, x + fw, y + fh};
    SetBkColor(dc, ref(c));
    ExtTextOutW(dc, 0, 0, ETO_OPAQUE, &r, nullptr, 0, nullptr);
    return;
  }
  int x0 = std::max<int>(x, area.left), x1 = std::min<int>(x + fw, area.right);
  int y0 = std::max<int>(y, area.top), y1 = std::min<int>(y + fh, area.bottom);
  if (x0 >= x1 || y0 >= y1) return;
  GdiFlush();
  for (int j = y0; j < y1; j++) std::fill(bits + (size_t)j * w + x0, bits + (size_t)j * w + x1, c);
}

void WinCanvas::shape(int x, int y, int sw, int sh, int r, Color c) {
  r = std::min(r, std::min(sw, sh) / 2);
  if (r <= 0) { fill(x, y, sw, sh, c); return; }
  fill(x, y + r, sw, sh - 2 * r, c);
  fill(x + r, y, sw - 2 * r, r, c);
  fill(x + r, y + sh - r, sw - 2 * r, r, c);
  for (int j = 0; j < r; j++) {
    for (int i = 0; i < r; i++) {
      float dx = r - i - 0.5f, dy = r - j - 0.5f, a = r + 0.5f - std::sqrt(dx * dx + dy * dy);
      int k = a >= 1 ? 256 : a <= 0 ? 0 : (int)(a * 256);
      if (!k) continue;
      int xs[] = {x + i, x + sw - 1 - i}, ys[] = {y + j, y + sh - 1 - j};
      for (int py : ys) for (int px : xs) {
        if (px < area.left || px >= area.right || py < area.top || py >= area.bottom) continue;
        uint32_t& d = bits[(size_t)py * w + px];
        uint32_t rb = ((d & 0xFF00FF) * (256 - k) + (c & 0xFF00FF) * k) >> 8 & 0xFF00FF;
        uint32_t g = ((d & 0x00FF00) * (256 - k) + (c & 0x00FF00) * k) >> 8 & 0x00FF00;
        d = rb | g;
      }
    }
  }
}

void WinCanvas::round(int x, int y, int rw, int rh, int r, Color fc, Color border) {
  if (!bits) {
    HBRUSH b = CreateSolidBrush(ref(fc));
    HPEN p = CreatePen(PS_SOLID, 1, ref(border == NO_COLOR ? fc : border));
    HGDIOBJ ob = SelectObject(dc, b), op = SelectObject(dc, p);
    RoundRect(dc, x, y, x + rw, y + rh, 2 * r, 2 * r);
    SelectObject(dc, ob);
    SelectObject(dc, op);
    DeleteObject(b);
    DeleteObject(p);
    return;
  }
  if (border != NO_COLOR) {
    shape(x, y, rw, rh, r, border);
    x++; y++; rw -= 2; rh -= 2; r--;
  }
  shape(x, y, rw, rh, r, fc);
}

// ---------------------------------------------------------------- colour emoji

struct Emoji {
  std::wstring text;
  int px, w, h, top;   // top: pixels from the bitmap's first row to the baseline
  std::vector<uint32_t> bits;
};

// GDI draws emoji in one colour. Direct2D is loaded only when a document contains one, so every
// other document starts without it. Each emoji is drawn once and kept.
static const Emoji* color_emoji(const std::wstring& s, int px) {
  static std::vector<Emoji> cache;
  static ID2D1DCRenderTarget* rt = nullptr;
  static IDWriteFactory* dw = nullptr;
  static bool tried = false;
  for (auto& e : cache) if (e.px == px && e.text == s) return e.bits.empty() ? nullptr : &e;
  if (!tried) {
    tried = true;
    ID2D1Factory* d2 = nullptr;
    if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, &d2))) return nullptr;
    D2D1_RENDER_TARGET_PROPERTIES p = D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_SOFTWARE,
                                       D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96, 96);
    if (FAILED(d2->CreateDCRenderTarget(&p, &rt))) rt = nullptr;
    if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), (IUnknown**)&dw))) dw = nullptr;
  }
  if (!rt || !dw) return nullptr;
  if (cache.size() > 500) cache.clear();
  Emoji e{s, px, px * 2, px * 2, px};
  WinCanvas c;
  c.size(e.w, e.h);
  std::fill(c.bits, c.bits + (size_t)e.w * e.h, 0);
  IDWriteTextFormat* fmt = nullptr;
  IDWriteTextLayout* tl = nullptr;
  ID2D1SolidColorBrush* br = nullptr;
  RECT all = {0, 0, e.w, e.h};
  bool ok = SUCCEEDED(dw->CreateTextFormat(L"Segoe UI Emoji", nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL,
                                           DWRITE_FONT_STRETCH_NORMAL, (float)px, L"", &fmt)) &&
            SUCCEEDED(dw->CreateTextLayout(s.data(), (UINT32)s.size(), fmt, px * 4.f, px * 2.f, &tl)) &&
            SUCCEEDED(rt->BindDC(c.dc, &all));
  if (ok) {
    DWRITE_LINE_METRICS lm;
    UINT32 n;
    if (SUCCEEDED(tl->GetLineMetrics(&lm, 1, &n))) e.top = (int)(lm.baseline + 0.5f);
    rt->BeginDraw();
    rt->Clear(D2D1::ColorF(0, 0, 0, 0));
    rt->CreateSolidColorBrush(D2D1::ColorF(0x808080), &br);
    if (br) rt->DrawTextLayout(D2D1::Point2F(0, 0), tl, br, (D2D1_DRAW_TEXT_OPTIONS)4 /* ENABLE_COLOR_FONT */);
    ok = SUCCEEDED(rt->EndDraw());
  }
  if (br) br->Release();
  if (tl) tl->Release();
  if (fmt) fmt->Release();
  GdiFlush();
  if (ok) e.bits.assign(c.bits, c.bits + (size_t)e.w * e.h);
  cache.push_back(std::move(e));
  return ok ? &cache.back() : nullptr;
}

// Lays premultiplied pixels over the bitmap.
void WinCanvas::blend(const uint32_t* src, int x, int y, int iw, int ih) {
  GdiFlush();
  for (int j = std::max<int>(area.top, y); j < std::min<int>(area.bottom, y + ih); j++) {
    for (int i = std::max<int>(area.left, x); i < std::min<int>(area.right, x + iw); i++) {
      uint32_t s = src[(size_t)(j - y) * iw + (i - x)], a = 255 - (s >> 24), &d = bits[(size_t)j * w + i];
      a += a >> 7;
      d = (s & 0xFFFFFF) + (((d & 0xFF00FF) * a >> 8) & 0xFF00FF) + (((d & 0xFF00) * a >> 8) & 0xFF00);
    }
  }
}

void WinCanvas::text(int font, int x, int baseline, const char* s, size_t n, Color c) {
  if (!n || x >= area.right || baseline < area.top - 200) return;
  Font& f = fonts[font];
  SetTextColor(dc, ref(c));
  SelectObject(dc, f.h);
  if (ascii(s, n)) {
    wchar_t buf[1024];
    INT dx[1024];
    for (size_t at = 0; at < n;) {
      int k = 0, w = 0;
      for (; k < 1024 && at < n; k++, at++) { buf[k] = (wchar_t)s[at]; dx[k] = f.adv[(int)s[at]]; w += dx[k]; }
      // A printer's own advances differ from the ones the page was laid out with.
      ExtTextOutW(dc, x, baseline, 0, nullptr, buf, k, bits ? nullptr : dx);
      x += w;
    }
    return;
  }
  segments(s, s + n, [&](const char* a, const char* b, bool emoji) {
    std::wstring u = wide(a, b - a);
    if (emoji) {
      emoji_font(f);
      const Emoji* e = bits ? color_emoji(u, f.px) : nullptr;
      if (e) {
        blend(e->bits.data(), x, baseline - e->top, e->w, e->h);
      } else {
        SelectObject(dc, f.emoji);
        ExtTextOutW(dc, x, baseline, 0, nullptr, u.data(), (UINT)u.size(), nullptr);
      }
      SelectObject(dc, f.h);
      x += f.emoji_w;
    } else {
      ExtTextOutW(dc, x, baseline, 0, nullptr, u.data(), (UINT)std::min<size_t>(u.size(), 8000), nullptr);
      x += text_width(font, a, b - a);
    }
  });
}

// ---------------------------------------------------------------- images

namespace {
struct Picture {
  IWICBitmap* src;
  HBITMAP dib = nullptr;
  uint32_t* px = nullptr;
  int w = 0, h = 0;
};
IWICImagingFactory* wic = nullptr;
}

// Cameras store the picture as the sensor saw it, and which way up it goes in the metadata.
static WICBitmapTransformOptions orientation(IWICBitmapFrameDecode* frame) {
  static const int turns[] = {0, WICBitmapTransformFlipHorizontal, WICBitmapTransformRotate180, WICBitmapTransformFlipVertical,
                              WICBitmapTransformRotate270 | WICBitmapTransformFlipHorizontal, WICBitmapTransformRotate90,
                              WICBitmapTransformRotate90 | WICBitmapTransformFlipHorizontal, WICBitmapTransformRotate270};
  IWICMetadataQueryReader* meta = nullptr;
  if (FAILED(frame->GetMetadataQueryReader(&meta))) return WICBitmapTransformRotate0;
  int n = 1;
  for (const wchar_t* key : {L"/app1/ifd/{ushort=274}", L"/ifd/{ushort=274}"}) {
    PROPVARIANT v = {};
    if (SUCCEEDED(meta->GetMetadataByName(key, &v)) && v.vt == VT_UI2) n = v.uiVal;
    PropVariantClear(&v);
  }
  meta->Release();
  return (WICBitmapTransformOptions)(n >= 1 && n <= 8 ? turns[n - 1] : 0);
}

bool image_load(const std::string& path, Image& out) {
  if (!wic) {
    (void)CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic)))) return false;
  }
  IWICBitmapDecoder* dec = nullptr;
  IWICBitmapFrameDecode* frame = nullptr;
  IWICFormatConverter* conv = nullptr;
  IWICBitmapScaler* shrunk = nullptr;
  IWICBitmap* bmp = nullptr;
  UINT w = 0, h = 0;
  // Opened here to be sure it is a file: "COM1.png" is a serial port on older versions of Windows.
  HANDLE f = CreateFileW(wide(path).c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
  if (f == INVALID_HANDLE_VALUE) return false;
  bool ok = GetFileType(f) == FILE_TYPE_DISK && SUCCEEDED(wic->CreateDecoderFromFileHandle((ULONG_PTR)f, nullptr, WICDecodeMetadataCacheOnDemand, &dec)) &&
            SUCCEEDED(dec->GetFrame(0, &frame)) && SUCCEEDED(frame->GetSize(&w, &h)) && w && h && (uint64_t)w * h <= 100000000 &&
            SUCCEEDED(wic->CreateFormatConverter(&conv)) &&
            SUCCEEDED(conv->Initialize(frame, GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom)) &&
            SUCCEEDED(wic->CreateBitmapScaler(&shrunk));
  if (ok) {
    UINT side = std::max<UINT>(IMAGE_SIDE, std::min(w, h));
    ok = SUCCEEDED(shrunk->Initialize(conv, (UINT)((uint64_t)w * IMAGE_SIDE / side), (UINT)((uint64_t)h * IMAGE_SIDE / side), WICBitmapInterpolationModeFant)) &&
         SUCCEEDED(wic->CreateBitmapFromSource(side > IMAGE_SIDE ? (IWICBitmapSource*)shrunk : conv, WICBitmapCacheOnLoad, &bmp));
  }
  auto turn = ok ? orientation(frame) : WICBitmapTransformRotate0;
  if (shrunk) shrunk->Release();
  if (conv) conv->Release();
  if (frame) frame->Release();
  if (dec) dec->Release();
  CloseHandle(f);
  if (!ok) return false;
  IWICBitmapFlipRotator* rot = nullptr;
  IWICBitmap* upright = nullptr;
  if (turn && SUCCEEDED(wic->CreateBitmapFlipRotator(&rot))) {
    if (SUCCEEDED(rot->Initialize(bmp, turn)) && SUCCEEDED(wic->CreateBitmapFromSource(rot, WICBitmapCacheOnLoad, &upright))) {
      bmp->Release();
      bmp = upright;
      if (turn & WICBitmapTransformRotate90) std::swap(w, h);
    }
    rot->Release();
  }
  UINT bw = 0, bh = 0;
  bmp->GetSize(&bw, &bh);
  out = {(int)w, (int)h, (int64_t)bw * bh, new Picture{bmp}};
  return true;
}

void image_free(Image& img) {
  if (auto* p = (Picture*)img.handle) {
    p->src->Release();
    if (p->dib) DeleteObject(p->dib);
    delete p;
  }
  img = {};
}

void WinCanvas::image(const Image& img, int x, int y, int iw, int ih) {
  auto* p = (Picture*)img.handle;
  if (iw <= 0 || ih <= 0 || (int64_t)iw * ih > 200000000) return;
  if (p->w != iw || p->h != ih) {
    if (p->dib) DeleteObject(p->dib);
    BITMAPINFO bi = {};
    bi.bmiHeader = {sizeof(BITMAPINFOHEADER), iw, -ih, 1, 32, BI_RGB};
    p->dib = CreateDIBSection(nullptr, &bi, DIB_RGB_COLORS, (void**)&p->px, nullptr, 0);
    p->w = iw;
    p->h = ih;
    if (!p->dib) { p->w = 0; return; }
    IWICBitmapScaler* sc = nullptr;
    if (SUCCEEDED(wic->CreateBitmapScaler(&sc))) {
      if (SUCCEEDED(sc->Initialize(p->src, iw, ih, WICBitmapInterpolationModeFant)))
        sc->CopyPixels(nullptr, iw * 4, (UINT)iw * ih * 4, (BYTE*)p->px);
      sc->Release();
    }
  }
  if (bits) {
    blend(p->px, x, y, iw, ih);
  } else {
    std::vector<uint32_t> flat(p->px, p->px + (size_t)iw * ih);
    for (uint32_t& s : flat) { uint32_t a = 255 - (s >> 24); s = (s & 0xFFFFFF) + a * 0x010101; }
    BITMAPINFO bi = {};
    bi.bmiHeader = {sizeof(BITMAPINFOHEADER), iw, -ih, 1, 32, BI_RGB};
    StretchDIBits(dc, x, y, iw, ih, 0, 0, iw, ih, flat.data(), &bi, DIB_RGB_COLORS, SRCCOPY);
  }
}
