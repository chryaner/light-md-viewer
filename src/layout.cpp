#include "layout.h"

#include <algorithm>

#include "util.h"

namespace {

bool is_cjk(uint32_t c) {
  return (c >= 0x2E80 && c < 0xA4D0) || (c >= 0xAC00 && c < 0xD7A4) || (c >= 0xF900 && c < 0xFB00) ||
         (c >= 0xFF00 && c < 0xFFF0) || (c >= 0x20000 && c < 0x40000);
}

struct Style {
  float em;           // font size relative to body text
  float line;         // line height relative to the font size
  bool bold = false;
  Ink ink = I_FG;
};

struct Atom {
  uint32_t off, len;
  int run;
  int w, pre, post;   // text width, and code padding on either side
  bool space, brk;    // brk: a line may end after this atom
  bool newline;
  uint32_t alt = 0, alt_len = 0;
};

struct Engine {
  const Doc& d;
  const std::vector<Image>& images;
  const LayoutParams& p;
  Layout out;
  Ink ink = I_FG;
  int margin = 0;     // bottom margin of the previous block, still to be collapsed with the next
  bool first = true;  // no top margin before the first block of a container
  int box = -1;
  std::vector<Atom> atoms;
  int blanks = 0;     // table cells drawn without a node behind them

  int px(float css) const { return (int)(css * p.scale + 0.5f); }
  int em(float e) const { return px(e * 16); }

  void space(int& y, int top) {
    y += first ? 0 : std::max(margin, top);
    margin = 0;
    first = false;
  }

  int font_for(const Run& r, const Style& s) const {
    bool mono = r.flags & RF_CODE;
    return font_get(mono, s.bold || (r.flags & RF_BOLD), r.flags & RF_ITALIC, std::max(1, em(s.em * (mono ? 0.875f : 1))));
  }

  static Ink ink_for(const Run& r, Ink base) {
    static const Ink map[] = {I_FG, I_KEYWORD, I_TITLE, I_CONST, I_STRING, I_BUILTIN, I_COMMENT, I_TAG, I_ADD, I_DEL};
    return r.link >= 0 ? I_LINK : r.tok ? map[r.tok] : base;
  }

  void image_size(int img, int avail, int& w, int& h) const {
    const ImageRef& ref = d.images[img];
    const Image& im = images[img];
    w = h = 0;
    if (!im.handle) return;
    float rw = (float)im.w, rh = (float)im.h, tw = rw, th = rh;
    if (ref.w) { tw = ref.w < 0 ? avail / p.scale * -ref.w / 100 : (float)ref.w; th = ref.h > 0 ? (float)ref.h : tw * rh / rw; }
    else if (ref.h > 0) { th = (float)ref.h; tw = th * rw / rh; }
    w = std::max(1, px(tw));
    h = std::max(1, px(th));
    if (h > 32768) { w = std::max(1, (int)((int64_t)w * 32768 / h)); h = 32768; }
    if (w > avail) { h = std::max(1, (int)((int64_t)h * avail / w)); w = avail; }
  }

  // Splits a leaf into the smallest pieces that can be placed: words, spaces, images, newlines.
  void split(const Node& n, const Style& s, int avail) {
    atoms.clear();
    int pad = px(0.3f * 16 * s.em);
    for (uint32_t ri = n.run0; ri < n.run1; ri++) {
      const Run& r = d.runs[ri];
      int font = font_for(r, s);
      if (r.flags & RF_IMAGE) {
        int w, h;
        image_size(r.img, avail, w, h);
        const std::string& alt = d.images[r.img].alt;
        if (w || alt.empty()) { atoms.push_back({r.off, r.len, (int)ri, w, 0, 0, false, true, false}); continue; }
        for (size_t a = 0, e; a < alt.size(); a = e) {
          bool sp = is_space(alt[a]);
          for (e = a + 1; e < alt.size() && is_space(alt[e]) == sp;) e++;
          int width = sp ? text_width(font, " ", 1) : text_width(font, alt.data() + a, e - a);
          atoms.push_back({r.off, r.len, (int)ri, width, 0, 0, sp, sp || e == alt.size(), false, (uint32_t)a, (uint32_t)(sp ? 0 : e - a)});
        }
        continue;
      }
      size_t begin = atoms.size();
      const char *base = d.text.data(), *q = base + r.off, *end = q + r.len;
      while (q < end) {
        const char* a = q;
        if (*q == '\n') { q++; atoms.push_back({(uint32_t)(a - base), 1, (int)ri, 0, 0, 0, false, true, true}); continue; }
        bool sp = *q == ' ', brk = sp;
        if (sp) while (q < end && *q == ' ') q++;
        else while (q < end && *q != ' ' && *q != '\n') {
          uint32_t c = utf8_next(q, end);
          const char* t = q;
          uint32_t next = q < end ? utf8_next(t, end) : 0;
          if (is_cjk(c) || is_cjk(next) || (c == '-' && is_alpha((char)next) && next < 128) || c == 0x200B) { brk = true; break; }
        }
        atoms.push_back({(uint32_t)(a - base), (uint32_t)(q - a), (int)ri, text_width(font, a, q - a), 0, 0, sp, brk, false});
      }
      if ((r.flags & RF_CODE) && atoms.size() > begin) { atoms[begin].pre = pad; atoms.back().post = pad; }
    }
  }

  void emit_line(size_t a, size_t b, int x, int width, int& y, const Style& s, Align align) {
    if (y > 1 << 29) return;  // a thousand very tall pictures would overflow the page
    while (b > a && (atoms[b - 1].space || atoms[b - 1].newline)) b--;
    int fs = em(s.em), lh = px(16 * s.em * s.line);
    FontMetrics body = font_metrics(font_get(false, s.bold, false, std::max(1, fs)));
    int above = (lh - body.ascent - body.descent) / 2 + body.ascent, below = lh - above, total = 0;
    for (size_t i = a; i < b; i++) {
      total += atoms[i].w + atoms[i].pre + atoms[i].post;
      const Run& r = d.runs[atoms[i].run];
      if (r.flags & RF_IMAGE) {
        int w, h;
        image_size(r.img, width, w, h);
        above = std::max(above, h + px(2));
      }
    }
    int cx = x + (align == A_CENTER ? std::max(0, (width - total) / 2) : align == A_RIGHT ? std::max(0, width - total) : 0);
    Line line{y, above + below, y + above, (uint32_t)out.frags.size(), 0, box};
    for (size_t i = a; i < b; i++) {
      const Atom& t = atoms[i];
      const Run& r = d.runs[t.run];
      cx += t.pre;
      bool same = i > a && atoms[i - 1].run == t.run && !(r.flags & RF_IMAGE);
      if (same) {
        out.frags.back().len += t.len;
        out.frags.back().w += t.w;
      } else {
        int iw = 0, ih = 0;
        if (r.flags & RF_IMAGE) image_size(r.img, width, iw, ih);
        out.frags.push_back({cx, t.w, ih, t.off, t.len, r.link, r.img, (int16_t)font_for(r, s), ink_for(r, s.ink),
                             (r.flags & RF_CODE) != 0, (r.flags & RF_STRIKE) != 0, t.alt, t.alt_len});
      }
      cx += t.w + t.post;
    }
    line.frag1 = (uint32_t)out.frags.size();
    out.lines.push_back(line);
    y += line.h;
  }

  // Cuts a word that is wider than the whole column so it wraps instead of running off the page.
  void chop(int width, const Style& s) {
    auto too_wide = [&](const Atom& a) { return a.w > width && !a.space && (a.alt_len || !(d.runs[a.run].flags & RF_IMAGE)); };
    if (std::none_of(atoms.begin(), atoms.end(), too_wide)) return;
    std::vector<Atom> all;
    all.swap(atoms);
    for (Atom a : all) {
      while (too_wide(a)) if (!cut(a, width, s)) break;
      atoms.push_back(a);
    }
  }

  // Places as much of the word as fits, and leaves the rest in `a`.
  bool cut(Atom& a, int width, const Style& s) {
    const Run& r = d.runs[a.run];
    int font = font_for(r, s);
    const char* t = a.alt_len ? d.images[r.img].alt.data() + a.alt : d.text.data() + a.off;
    // No glyph is narrower than a pixel or longer than four bytes, which bounds the search.
    size_t len = a.alt_len ? a.alt_len : a.len, lo = 1, hi = std::min(len, (size_t)width * 4 + 4);
    while (lo < hi) {
      size_t mid = (lo + hi + 1) / 2, whole = mid;
      while (whole && whole < len && utf8_cont(t[whole])) whole--;
      if (text_width(font, t, whole) <= width) lo = mid; else hi = mid - 1;
    }
    while (lo > 1 && utf8_cont(t[lo])) lo--;
    while (lo < len && utf8_cont(t[lo])) lo++;
    if (lo >= len) return false;
    Atom head = a;
    (a.alt_len ? head.alt_len : head.len) = (uint32_t)lo;
    head.w = text_width(font, t, lo);
    head.post = 0;
    head.brk = true;
    atoms.push_back(head);
    (a.alt_len ? a.alt : a.off) += (uint32_t)lo;
    (a.alt_len ? a.alt_len : a.len) -= (uint32_t)lo;
    a.pre = 0;
    a.w -= head.w;
    return true;
  }

  void flow_text(const Node& n, int x, int width, int& y, const Style& s, Align align) {
    split(n, s, width);
    chop(width, s);
    size_t start = 0, last = 0;  // `last` is one past the latest place the line could break
    int used = 0;
    for (size_t i = 0; i < atoms.size(); i++) {
      const Atom& t = atoms[i];
      int w = t.w + t.pre + t.post;
      if (used + (t.space ? 0 : w) > width && i > start) {
        size_t cut = last > start ? last : i;
        emit_line(start, cut, x, width, y, s, align);
        start = last = cut;
        while (start < i && atoms[start].space) start++;
        used = 0;
        for (size_t j = start; j < i; j++) used += atoms[j].w + atoms[j].pre + atoms[j].post;
      }
      if (start == i && t.space && i > 0) { start = i + 1; last = start; continue; }
      used += w;
      if (t.brk) last = i + 1;
      if (t.newline) {
        emit_line(start, i + 1, x, width, y, s, align);
        start = last = i + 1;
        used = 0;
      }
    }
    if (start < atoms.size()) emit_line(start, atoms.size(), x, width, y, s, align);
  }

  void code(int id, int x, int width, int& y, float size, Ink base) {
    const Node& n = d.nodes[id];
    int padx = px(16), pady = px(14), top = y;
    int fs = std::max(1, em(size)), lh = px(16 * size * 1.5f);
    int font = font_get(true, false, false, fs);
    FontMetrics m = font_metrics(font);
    out.decos.push_back({D_ROUND, I_CODE_BG, I_SOFT, x, y, width, 0, px(6), 0, -1});
    size_t deco = out.decos.size() - 1;
    int b = (int)out.boxes.size(), widest = 0;
    out.boxes.push_back({x + padx, y + 1, std::max(1, width - 2 * padx), 0, 0, 0, id});
    y += pady;

    uint32_t at = n.off, end = n.off + n.len, ri = n.run0;
    while (at <= end) {
      size_t nl = d.text.find('\n', at);
      uint32_t stop = (uint32_t)std::min<size_t>(nl, end);
      Line line{y, lh, y + (lh - m.ascent - m.descent) / 2 + m.ascent, (uint32_t)out.frags.size(), 0, b};
      int cx = x + padx;
      while (at < stop && ri < n.run1) {
        const Run& r = d.runs[ri];
        uint32_t rend = r.off + r.len, e = std::min(rend, stop);
        // Minified files put megabytes on one line. Pieces let painting skip what is out of view.
        if (e > at + 512) { e = at + 512; while (utf8_cont(d.text[e])) e--; }
        if (e > at) {
          int w = text_width(font, d.text.data() + at, e - at), room = x + width - padx - cx;
          if (p.paper && w > room) {
            while (e > at && w > room) {
              do e--; while (e > at && utf8_cont(d.text[e]));
              w = text_width(font, d.text.data() + at, e - at);
            }
            if (e == at && cx == x + padx) break;
            if (e == at) {
              line.frag1 = (uint32_t)out.frags.size();
              out.lines.push_back(line);
              y += lh;
              line.y = y;
              line.base += lh;
              line.frag0 = line.frag1;
              cx = x + padx;
              continue;
            }
          }
          out.frags.push_back({cx, w, 0, at, e - at, -1, -1, (int16_t)font, ink_for(r, base), false, false, 0, 0});
          cx += w;
          at = e;
        }
        if (at >= rend) ri++;
      }
      line.frag1 = (uint32_t)out.frags.size();
      out.lines.push_back(line);
      widest = std::max(widest, cx - x - padx);
      y += lh;
      at = stop + 1;
      while (ri < n.run1 && d.runs[ri].off + d.runs[ri].len <= at) ri++;
    }
    y += pady;
    out.decos[deco].h = y - top;
    out.boxes[b].h = y - top - 2;
    out.boxes[b].content = widest;
  }

  void table(int id, int x, int width, int& y) {
    const Node& t = d.nodes[id];
    int cols = std::max(1, t.num), padx = px(13), pady = px(6);
    if (p.paper) padx = std::min(padx, std::max(1, width / (cols * 4)));
    Style s{0.95f, 1.65f};
    std::vector<int> want(cols, 0), need(cols, 0);
    for (int r = t.child; r >= 0; r = d.nodes[r].next) {
      for (int k = d.nodes[r].child; k >= 0; k = d.nodes[k].next) {
        int c = d.nodes[k].num;
        if (d.nodes[k].kind != K_CELL || c >= cols) continue;
        Style cs = s;
        cs.bold = d.nodes[k].header;
        split(d.nodes[k], cs, width);
        int line = 0, word = 0;
        for (const Atom& a : atoms) {
          int w = a.w + a.pre + a.post;
          if (a.newline) line = 0;
          line += w;
          word = a.space ? 0 : word + w;
          want[c] = std::max(want[c], line);
          need[c] = std::max(need[c], word);
          if (a.brk) word = 0;
        }
      }
    }
    int rule = std::max(1, (int)p.scale), chrome = cols * 2 * padx + rule, avail = std::max(1, width - chrome), sum = 0, least = 0;
    for (int c = 0; c < cols; c++) { need[c] = std::min(need[c], px(320)); want[c] = std::max(want[c], need[c]); sum += want[c]; least += need[c]; }
    std::vector<int> cw = want;
    if (sum > avail) {
      int64_t slack = std::max(0, avail - least), give = std::max(1, sum - least);
      sum = 0;
      for (int c = 0; c < cols; c++) { cw[c] = need[c] + (int)((want[c] - need[c]) * slack / give); sum += cw[c]; }
    }
    if (p.paper && least > avail) {
      sum = 0;
      for (int c = 0; c < cols; c++) { cw[c] = std::max(1, (int)((int64_t)need[c] * avail / least)); sum += cw[c]; }
    }
    int total = sum + chrome, b = -1, top = y;
    if (total > width && !p.paper) {
      b = (int)out.boxes.size();
      out.boxes.push_back({x, y, width, 0, total, 0, id});
    }
    box = b;
    int row = 0;
    for (int r = t.child; r >= 0; r = d.nodes[r].next, row++) {
      int cx = x, bottom = y;
      size_t deco0 = out.decos.size();
      for (int c = 0, k = d.nodes[r].child; c < cols && d.nodes[r].child >= 0; c++) {
        static const Node empty{K_CELL};
        bool here = k >= 0 && d.nodes[k].num == c;
        if (!here && ++blanks > 500000) { cx += cw[c] + 2 * padx; continue; }
        const Node& cell = here ? d.nodes[k] : empty;
        if (here) k = d.nodes[k].next;
        Style cs = s;
        cs.bold = cell.header;
        cs.ink = ink;
        int cy = y + rule + pady;
        out.decos.push_back({D_FILL, cell.header || row % 2 == 0 ? I_STRIPE : INK_COUNT, I_BORDER, cx, y, cw[c] + 2 * padx + rule, 0, rule, 0, b});
        flow_text(cell, cx + padx, cw[c], cy, cs, cell.align);
        if (cy == y + rule + pady) cy += px(16 * s.em * s.line);
        bottom = std::max(bottom, cy + pady);
        cx += cw[c] + 2 * padx;
      }
      // Cells share borders: each is one border taller and wider than its slot.
      for (size_t i = deco0; i < out.decos.size(); i++) out.decos[i].h = bottom - y + rule;
      y = bottom;
    }
    y += rule;
    box = -1;
    if (b >= 0) { y += px(8); out.boxes[b].h = y - top; }
  }

  void block(int id, int x, int width, int& y, bool top_level) {
    const Node& n = d.nodes[id];
    Chunk ch{y, 0, n.kind == K_HEAD, (uint32_t)out.lines.size(), 0, (uint32_t)out.decos.size(), 0};
    switch (n.kind) {
      case K_PARA: {
        if (n.run0 == n.run1) return;
        space(y, 0);
        flow_text(n, x, width, y, {1, 1.65f, false, ink}, n.align);
        margin = n.tight ? 0 : em(1);
        break;
      }
      case K_HEAD: {
        static const float sizes[] = {2, 1.5f, 1.25f, 1, 0.9f, 0.85f};
        int lv = std::min(std::max<int>(n.level, 1), 6);
        float e = sizes[lv - 1];
        space(y, em(1.6f * e));
        flow_text(n, x, width, y, {e, 1.3f, true, lv == 6 ? I_MUTED : ink}, n.align);
        if (lv <= 2) {
          y += em(0.3f * e);
          out.decos.push_back({D_FILL, I_SOFT, INK_COUNT, x, y, width, std::max(1, px(1)), 0, 0, -1});
          y += std::max(1, px(1));
        }
        margin = em(0.6f * e);
        break;
      }
      case K_CODE: space(y, 0); code(id, x, width, y, 0.875f, ink); margin = em(1); break;
      case K_FRONT: {
        space(y, 0);
        int font = font_get(false, false, false, std::max(1, em(0.78f)));
        const char* label = "Front matter";
        out.pill = {D_PILL, INK_COUNT, I_SOFT, x, y, text_width(font, label, 12) + px(18), px(24), 0, font, -1};
        out.has_pill = true;
        out.decos.push_back(out.pill);
        y += px(24);
        if (p.front_open) { y += px(8); code(id, x, width, y, 0.75f, I_MUTED); }
        margin = em(1.6f);
        break;
      }
      case K_RULE:
        space(y, em(2));
        out.decos.push_back({D_FILL, I_BORDER, INK_COUNT, x, y, width, std::max(1, px(1)), 0, 0, -1});
        y += std::max(1, px(1));
        margin = em(2);
        break;
      case K_QUOTE: {
        space(y, 0);
        size_t bar = out.decos.size();
        out.decos.push_back({D_FILL, I_BORDER, INK_COUNT, x, y, px(4), 0, 0, 0, -1});
        Ink saved = ink;
        ink = I_MUTED;
        first = true;
        children(n, x + px(20), std::max(px(40), width - px(20)), y);
        ink = saved;
        first = false;
        out.decos[bar].h = y - out.decos[bar].y;
        margin = em(1);
        break;
      }
      case K_LIST: {
        list(n, x, width, y);
        break;
      }
      case K_TABLE: space(y, 0); table(id, x, width, y); margin = em(1); break;
      default: children(n, x, width, y);
    }
    if (top_level) {
      ch.y1 = y;
      ch.line1 = (uint32_t)out.lines.size();
      ch.deco1 = (uint32_t)out.decos.size();
      out.chunks.push_back(ch);
    }
  }

  int depth = 0;

  void list(const Node& n, int x, int width, int& y) {
    space(y, depth ? em(0.25f) : 0);
    int indent = em(1.8f), num = n.num, inner = std::max(px(40), width - indent);
    bool head = true;
    depth++;
    for (int k = n.child; k >= 0; k = d.nodes[k].next, num++) {
      const Node& item = d.nodes[k];
      if (!head) y += std::max(margin, em(0.25f));
      head = false;
      margin = 0;
      first = true;
      size_t line0 = out.lines.size();
      int top = y;
      children(item, x + indent, inner, y);
      if (y == top) y += px(16 * 1.65f);
      int font = font_get(false, false, false, std::max(1, em(1)));
      FontMetrics m = font_metrics(font);
      int lh = px(16 * 1.65f), base = top + (lh - m.ascent - m.descent) / 2 + m.ascent;
      if (out.lines.size() > line0 && out.lines[line0].box < 0) base = out.lines[line0].base;
      if (item.task >= 0) {
        int s = px(13);
        out.decos.push_back({D_CHECK, I_LINK, I_BORDER, x + indent - s - px(8), base - s + px(1), s, s, item.task, 0, -1});
      } else if (n.ordered) {
        std::string t = std::to_string(num) + ".";
        out.decos.push_back({D_NUMBER, ink, INK_COUNT, x + indent - px(7) - text_width(font, t.data(), t.size()), base, 0, 0, num, font, -1});
      } else {
        int s = std::max(3, px(6));
        DecoKind kind = depth == 1 ? D_DISC : depth == 2 ? D_RING : D_SQUARE;
        out.decos.push_back({kind, ink, ink, x + indent - px(16), base - px(5) - s / 2, s, s, 0, 0, -1});
      }
      first = false;
    }
    depth--;
    margin = depth ? 0 : em(1);
  }

  void children(const Node& n, int x, int width, int& y) {
    bool top_level = n.kind == K_DOC;
    for (int k = n.child; k >= 0; k = d.nodes[k].next) block(k, x, width, y, top_level);
  }
};

}  // namespace

Layout layout(const Doc& doc, const std::vector<Image>& images, const LayoutParams& p) {
  Engine e{doc, images, p};
  e.out.frags.reserve(doc.runs.size() * 2);
  e.out.lines.reserve(doc.text.size() / 40 + 16);
  int y = p.top;
  if (!doc.nodes.empty()) e.children(doc.nodes[0], p.x, std::max(1, p.width), y);
  e.out.height = y + p.bottom;
  return std::move(e.out);
}
