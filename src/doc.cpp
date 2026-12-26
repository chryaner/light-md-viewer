#include "doc.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <unordered_map>

#include "../third_party/md4c/md4c.h"
#include "util.h"

extern "C" {
#include "../third_party/md4c/entity.h"
}

std::string slugify(const std::string& s) {
  std::string out;
  const char *p = s.data(), *end = p + s.size();
  while (p < end) {
    uint32_t c = utf8_next(p, end);
    if (c == ' ' || c == '-') out += '-';
    else if (c == '_' || (c < 0x80 && (is_digit((char)c) || is_alpha((char)c)))) out += lower((char)c);
    // Letters outside ASCII stay; the general punctuation, symbol and emoji ranges do not.
    else if (c >= 0xC0 && !(c >= 0x2000 && c < 0x2C00) && !(c >= 0x3000 && c < 0x3040) && c < 0xFE00) utf8_put(out, fold_char(c));
  }
  return out;
}

std::string Doc::source(uint32_t from, uint32_t to) const {
  std::string out;
  auto t = std::partition_point(tabs.begin(), tabs.end(), [&](const Tab& z) { return z.off < from; });
  for (; t != tabs.end() && t->off + t->len <= to; ++t) {
    out.append(text, from, t->off - from);
    out += '\t';
    from = t->off + t->len;
  }
  return out.append(text, from, to - from);
}

namespace {

void decode_entity(const char* s, size_t n, std::string& out) {
  if (n > 3 && s[1] == '#') {
    bool x = lower(s[2]) == 'x';
    utf8_put(out, (uint32_t)strtoul(std::string(s + (x ? 3 : 2), s + n).c_str(), nullptr, x ? 16 : 10));
  } else if (const ENTITY* e = entity_lookup(s, n)) {
    utf8_put(out, e->codepoints[0]);
    if (e->codepoints[1]) utf8_put(out, e->codepoints[1]);
  } else {
    out.append(s, n);
  }
}

// The length of the entity at `s`, or 0.
size_t entity_length(const char* s, const char* end) {
  const char* e = s + 1;
  while (e < end && e - s < 32 && *e != ';' && !is_space(*e)) e++;
  return e < end && *e == ';' ? e + 1 - s : 0;
}

std::string decode(const std::string& s) {
  std::string out;
  for (size_t i = 0; i < s.size();) {
    size_t n = s[i] == '&' ? entity_length(&s[i], s.data() + s.size()) : 0;
    if (n) decode_entity(&s[i], n, out);
    else out += s[i], n = 1;
    i += n;
  }
  return out;
}

// Nesting costs stack in layout. Past this depth containers stop indenting, so a hostile file made
// of ten thousand '>' cannot overflow it.
constexpr size_t MAX_DEPTH = 48;

struct Builder {
  Doc d;
  std::vector<int> stack;  // open containers; -1 marks one flattened by MAX_DEPTH
  int leaf = -1;
  bool implied = false;    // the leaf was opened by loose text and closes with the next block
  uint16_t flags = 0;
  int bold = 0, italic = 0, code = 0, strike = 0;
  std::vector<int> link;
  size_t addresses = 0, copied = 0, cells = 0;
  std::unordered_map<std::string, int> slugs;  // how often each was used
  int img = -1, img_depth = 0;
  std::string lang;
  std::vector<Align> align;
  std::string skip;        // "</script" or "</style" while inside one
  std::string html;
  std::string span;        // an inline tag or comment that continues on the next line
  char quote = 0;          // the one open in `span`
  int marks = 0;
  int column = 0, before = -1;  // the next cell's, and the cell to its left
  bool placed = false, row_start = false;
  int column_was = 0;      // of the last cell with text
  std::vector<Align> columns;
  const char *src = nullptr, *src_end = nullptr, *at = nullptr;  // `at` is how far parsing has come
  const char* skip_to = nullptr;  // the tag that will end `skip`
  bool no_script_end = false, no_style_end = false;
  uint32_t line0 = 0, col = 0;  // where the current line of code starts, and its width so far
  bool pre = false;

  int parent() const {
    for (size_t i = stack.size(); i--;) if (stack[i] >= 0) return stack[i];
    return 0;
  }

  int add(Kind k) {
    int p = d.nodes.empty() ? -1 : parent(), id = (int)d.nodes.size();
    d.nodes.push_back(Node{k});
    if (p >= 0) {
      if (d.nodes[p].last >= 0) d.nodes[d.nodes[p].last].next = id;
      else d.nodes[p].child = id;
      d.nodes[p].last = id;
    }
    return id;
  }

  int push(Kind k) {
    close_implied();
    bool flat = stack.size() >= MAX_DEPTH && (k == K_QUOTE || k == K_LIST || k == K_ITEM);
    stack.push_back(flat ? -1 : add(k));
    return stack.back();
  }

  void pop() {
    close_implied();
    if (stack.size() > 1) stack.pop_back();
  }

  Node& open(Kind k) {
    close_implied();
    if (leaf >= 0) close();
    leaf = add(k);
    Node& n = d.nodes[leaf];
    n.off = (uint32_t)d.text.size();
    n.run0 = (uint32_t)d.runs.size();
    n.align = align.empty() ? A_LEFT : align.back();
    line0 = n.off;
    col = 0;
    return n;
  }

  void close() {
    if (leaf < 0) return;
    Node& n = d.nodes[leaf];
    n.len = (uint32_t)d.text.size() - n.off;
    n.run1 = (uint32_t)d.runs.size();
    if (n.kind == K_HEAD && n.len) {
      std::string t = d.text.substr(n.off, n.len);
      std::string slug = slugify(t), id = slug;
      for (int& i = slugs[slug]; d.anchors.count(id);) id = slug + "-" + std::to_string(++i);
      if (!id.empty()) d.anchors[id] = n.off;
      for (size_t at; (at = t.find("\xEF\xBF\xBC")) != std::string::npos;) t.erase(at, 3);
      size_t b = t.find_first_not_of(' ');
      if (b != std::string::npos) d.headings.push_back({n.level, n.off, t.substr(b)});
    }
    d.text += '\n';
    leaf = -1;
    implied = false;
  }

  void close_implied() { if (implied) close(); }

  void need_leaf() {
    if (leaf >= 0) return;
    Node& n = open(K_PARA);
    int p = parent();
    n.tight = d.nodes[p].kind == K_ITEM;
    implied = true;
  }

  void put(const char* s, size_t n) {
    if (!n || !skip.empty()) return;
    std::string fewer;
    if (std::any_of(s, s + n, [](char c) { return (unsigned char)c >= 0xCC; })) {
      fewer = limit_marks(s, n, marks);
      s = fewer.data();
      if (!(n = fewer.size())) return;
    } else {
      marks = 0;
    }
    if (img >= 0) { d.images[img].alt.append(s, n); return; }
    need_leaf();
    uint16_t f = (bold ? RF_BOLD : 0) | (italic ? RF_ITALIC : 0) | (code ? RF_CODE : 0) | (strike ? RF_STRIKE : 0);
    add_run(s, n, f, -1);
  }

  void add_run(const char* s, size_t n, uint16_t f, int image) {
    int l = link.empty() ? -1 : link.back();
    uint32_t off = (uint32_t)d.text.size();
    d.text.append(s, n);
    if (image < 0 && d.runs.size() > d.nodes[leaf].run0) {
      Run& r = d.runs.back();
      if (r.flags == f && r.link == l && r.img < 0) { r.len += (uint32_t)n; return; }
    }
    d.runs.push_back({off, (uint32_t)n, f, T_NONE, l, image});
  }

  void put_image(ImageRef ref) {
    need_leaf();
    d.images.push_back(std::move(ref));
    add_run("\xEF\xBF\xBC", 3, RF_IMAGE, (int)d.images.size() - 1);
  }

  void entity(const char* s, size_t n) {
    std::string out;
    decode_entity(s, n, out);
    put(out.data(), out.size());
  }

  void html_text(const char* s, const char* end) {
    while (s < end) {
      if (*s == '&') {
        if (size_t n = entity_length(s, end)) { entity(s, n); s += n; continue; }
      }
      if (is_space(*s) && !pre) {
        while (s < end && is_space(*s)) s++;
        bool lead = leaf < 0 || d.text.size() == d.nodes[leaf].off || d.text.back() == ' ' || d.text.back() == '\n';
        if (!lead) put(" ", 1);
        continue;
      }
      const char* e = s + 1;
      while (e < end && *e != '&' && (pre || !is_space(*e))) e++;
      put(s, e - s);
      s = e;
    }
  }

  static std::string attr(const std::string& tag, const char* name) {
    std::string low = lower(tag), key = name;
    for (size_t at = low.find(key); at != std::string::npos; at = low.find(key, at + 1)) {
      if (at == 0 || !(is_space(low[at - 1]) || low[at - 1] == '"' || low[at - 1] == '\'')) continue;
      size_t i = at + key.size();
      while (i < tag.size() && is_space(tag[i])) i++;
      if (i >= tag.size() || tag[i] != '=') continue;
      for (i++; i < tag.size() && is_space(tag[i]);) i++;
      if (i >= tag.size()) return "";
      char q = tag[i];
      if (q == '"' || q == '\'') {
        size_t e = tag.find(q, i + 1);
        return decode(tag.substr(i + 1, e == std::string::npos ? e : e - i - 1));
      }
      size_t e = i;
      while (e < tag.size() && !is_space(tag[e]) && tag[e] != '>') e++;
      return decode(tag.substr(i, e - i));
    }
    return "";
  }

  static int length(const std::string& v) {
    int n = atoi(v.c_str());
    if (n <= 0 || n > 10000) return 0;
    return v.back() == '%' ? -std::min(n, 100) : n;
  }

  static void bump(int& n, bool closing) { n = closing ? std::max(0, n - 1) : n + 1; }

  // The handful of HTML tags READMEs really use. Everything else is dropped and its text kept.
  void tag(const std::string& t) {
    bool closing = t[0] == '/';
    size_t i = closing, e = i;
    while (e < t.size() && (is_alpha(t[e]) || is_digit(t[e]))) e++;
    std::string n = lower(t.substr(i, e - i));
    if (n == "script" || n == "style") { if (!closing) { skip = "</" + n; skip_to = nullptr; } return; }
    element(t, n, closing);
    std::string id = closing ? "" : attr(t, "id");
    if (!id.empty()) d.anchors.emplace(id, (uint32_t)d.text.size());
  }

  void element(const std::string& t, const std::string& n, bool closing) {
    if (n == "b" || n == "strong") bump(bold, closing);
    else if (n == "i" || n == "em") bump(italic, closing);
    else if (n == "code" || n == "kbd" || n == "samp" || n == "tt") bump(code, closing);
    else if (n == "s" || n == "del" || n == "strike") bump(strike, closing);
    else if (n == "br") { if (leaf >= 0) put("\n", 1); }
    else if (n == "img") {
      ImageRef r{attr(t, "src"), attr(t, "alt"), length(attr(t, "width")), length(attr(t, "height"))};
      int m = 0;
      r.alt = limit_marks(r.alt.data(), r.alt.size(), m);
      if (!r.src.empty()) put_image(r);
    } else if (n == "a") {
      if (closing) { if (!link.empty()) link.pop_back(); return; }
      std::string id = attr(t, "name");
      if (!id.empty()) d.anchors.emplace(id, (uint32_t)d.text.size());
      std::string href = attr(t, "href");
      if (!href.empty()) d.links.push_back(href);
      link.push_back(href.empty() ? -1 : (int)d.links.size() - 1);
    } else if (n == "hr") { if (leaf < 0 || implied) { close_implied(); add(K_RULE); } }
    else if (n == "p" || n == "div" || n == "center" || (n.size() == 2 && n[0] == 'h' && n[1] >= '1' && n[1] <= '6')) {
      if (leaf >= 0 && !implied && d.nodes[leaf].kind != K_HEAD && !html_block) return;
      if (leaf >= 0) close();
      if (closing) { if (!align.empty()) align.pop_back(); return; }
      std::string a = lower(attr(t, "align"));
      Align inherit = align.empty() ? A_LEFT : align.back();
      align.push_back(a == "center" || n == "center" ? A_CENTER : a == "right" ? A_RIGHT : a == "left" ? A_LEFT : inherit);
      if (n[0] == 'h') { open(K_HEAD).level = (uint8_t)(n[1] - '0'); }
    } else if (n == "li" || n == "tr" || n == "summary" || n == "details" || n == "table" || n == "ul" || n == "ol") {
      if (!html_block) return;
      close_implied();
      if (n == "li" && !closing) put("\xE2\x80\xA2 ", 4);
      if (n == "summary") bump(bold, closing);
    } else if ((n == "td" || n == "th") && closing) put("  ", 2);
    else if (n == "pre" && html_block) { close_implied(); pre = !closing; bump(code, closing); }
  }

  bool html_block = false;

  const char* skip_end(const char* s, const char* end) const {
    for (;; s++) {
      s = std::search(s, end, skip.begin(), skip.end(), [](char a, char b) { return lower(a) == b; });
      if (s == end) return end;
      const char* after = s + skip.size();
      if (after < end && (*after == '>' || *after == '/' || is_space(*after))) return s;
    }
  }

  void raw_html(const char* s, size_t len) {
    const char* end = s + len;
    while (s < end) {
      if (!skip.empty()) {
        // Code is full of '<', so nothing but the closing tag counts.
        s = skip_end(s, end);
        if (s == end) return;
        s = std::find(s, end, '>');
        if (s < end) s++;
        skip.clear();
        continue;
      }
      if (*s != '<') {
        const char* e = (const char*)memchr(s, '<', end - s);
        if (!e) e = end;
        html_text(s, e);
        s = e;
        continue;
      }
      if (end - s >= 4 && !memcmp(s, "<!--", 4)) {
        const char* e = s + 4;
        while (e + 3 <= end && memcmp(e, "-->", 3)) e++;
        s = e + 3 <= end ? e + 3 : end;
        continue;
      }
      const char* e = s + 1;
      char quote = 0;
      while (e < end && (quote || *e != '>')) {
        if (quote) { if (*e == quote) quote = 0; }
        else if (*e == '"' || *e == '\'') quote = *e;
        e++;
      }
      if (e >= end) { html_text(s, end); return; }
      if (e > s + 1) tag(std::string(s + 1, e));
      s = e + 1;
    }
  }

  // MD4C hands over an inline tag one line at a time.
  void inline_html(const char* s, size_t n) {
    span.append(s, n);
    auto ends = [&](const char* with) { size_t k = strlen(with); return span.size() >= k && !span.compare(span.size() - k, k, with); };
    const char* stop = !span.compare(0, 4, "<!--") ? "-->" : !span.compare(0, 9, "<![CDATA[") ? "]]>" : !span.compare(0, 2, "<?") ? "?>" : ">";
    for (const char* p = s; p < s + n; p++) quote = quote ? (*p == quote ? 0 : quote) : *p == '"' || *p == '\'' ? *p : 0;
    if (!ends(stop)) return;
    if (stop[1] || !quote) flush_span();
  }

  void flush_span() {
    quote = 0;
    if (span.empty()) return;
    std::string s;
    s.swap(span);
    raw_html(s.data(), s.size());
  }

  // A script can run on past a blank line, which ends the block. One that never closes hides nothing more.
  void settle_skip() {
    if (skip.empty()) return;
    bool& never = skip == "</script" ? no_script_end : no_style_end;
    if (!skip_to && !never) {
      skip_to = skip_end(at, src_end);
      never = skip_to == src_end;
    }
    if (never || at > skip_to) skip.clear();
  }

  void end_text() {
    flush_span();
    settle_skip();
    bold = italic = code = strike = 0;
  }

  const char* line_start(const char* s) const {
    while (s > src && s[-1] != '\n' && s[-1] != '\r') s--;
    return s;
  }

  // MD4C passes over an empty cell written '||', and what follows would slip one column to the left.
  // The bars in the source tell which column the text at `s` is really in.
  void place_cell(const char* s) {
    if (placed || leaf < 0 || d.nodes[leaf].kind != K_CELL) return;
    const char* from = at;
    if (row_start) from = line_start(s);
    int bars = 0;
    for (const char* p = from; p < s; p++) { if (*p == '\\') p++; else bars += *p == '|'; }
    int c = row_start ? std::max(0, bars - 1) : column_was + bars;
    Node& n = d.nodes[leaf];
    n.num = std::max(n.num, c);
    column_was = n.num;
    column = n.num + 1;
    placed = true;
    row_start = false;
  }

  void end_row() {
    int row = parent();
    pop();
    if (d.nodes[row].kind != K_ROW) return;
    for (int k = d.nodes[row].child; k >= 0; k = d.nodes[k].next)
      if ((size_t)d.nodes[k].num < columns.size()) d.nodes[k].align = columns[d.nodes[k].num];
  }

  // One '|' makes a whole row of empty cells. Past this many, only cells with text are kept.
  void drop_empty_cell() {
    if (++cells <= 500000 || d.nodes.back().kind != K_CELL || d.nodes.back().run0 != d.nodes.back().run1) return;
    Node& row = d.nodes[parent()];
    row.last = before;
    (before >= 0 ? d.nodes[before].next : row.child) = -1;
    d.nodes.pop_back();
    d.text.pop_back();
  }

  // Code keeps its columns: a tab becomes the spaces up to the next stop, and is remembered for copying.
  void code_text(const char* s, size_t n) {
    const char* end = s + n;
    bool given = s >= src && end <= src_end && s < end;
    if (given && leaf >= 0 && d.nodes[leaf].kind == K_CODE && col && col == d.text.size() - line0) indent_tabs(s);
    while (s < end) {
      const char* e = s;
      while (e < end && *e != '\t' && *e != '\r' && *e != '\n') col += !utf8_cont(*e++);
      put(s, e - s);
      if (e < end && *e == '\t') {
        uint32_t w = 4 - col % 4, was = (uint32_t)d.text.size();
        put("    ", w);
        if (d.text.size() == was + w) d.tabs.push_back({was, w});
        col += w;
      } else if (e < end && *e == '\n') {
        put("\n", 1);
        line0 = (uint32_t)d.text.size();
        col = 0;
      }
      s = e + 1;
    }
  }

  // MD4C has turned the indentation before `s` into `col` spaces. Find the tabs it was made of.
  void indent_tabs(const char* s) {
    if (d.text.find_first_not_of(' ', line0) != std::string::npos) return;
    const char* line = line_start(s);
    uint32_t total = 0, at = 0;
    auto step = [](uint32_t c, char ch) { return ch == '\t' ? 4 - c % 4 : utf8_cont(ch) ? 0u : 1u; };
    for (const char* p = line; p < s; p++) total += step(total, *p);
    if (total < col) return;
    for (const char* p = line; p < s; p++) {
      uint32_t w = step(at, *p);
      if (*p == '\t' && at >= total - col) d.tabs.push_back({line0 + at - (total - col), w});
      at += w;
    }
  }
};

std::string attr_text(const MD_ATTRIBUTE& a) {
  Builder b;  // borrows entity() to decode, and throws the document away
  b.add(K_DOC);
  b.stack.push_back(0);
  for (unsigned i = 0; a.size && a.substr_offsets[i] < a.size; i++) {
    const char* s = a.text + a.substr_offsets[i];
    unsigned n = a.substr_offsets[i + 1] - a.substr_offsets[i];
    if (a.substr_types[i] == MD_TEXT_ENTITY) b.entity(s, n);
    else b.put(s, n);
  }
  return b.d.text;
}

// A reference used a thousand times is one line in the file and a thousand copies here.
std::string address(Builder& b, const MD_ATTRIBUTE& a) {
  if (a.size > 5 && lower(std::string(a.text, 5)) == "data:") return "";  // never shown, and often megabytes
  b.addresses += a.size;
  return b.addresses > (16 << 20) ? "" : attr_text(a);
}

int enter_block(MD_BLOCKTYPE t, void* detail, void* u) {
  Builder& b = *(Builder*)u;
  switch (t) {
    case MD_BLOCK_QUOTE: b.push(K_QUOTE); break;
    case MD_BLOCK_UL: b.push(K_LIST); break;
    case MD_BLOCK_OL: {
      int n = b.push(K_LIST);
      if (n >= 0) { b.d.nodes[n].ordered = true; b.d.nodes[n].num = (int)((MD_BLOCK_OL_DETAIL*)detail)->start; }
      break;
    }
    case MD_BLOCK_LI: {
      auto* li = (MD_BLOCK_LI_DETAIL*)detail;
      int n = b.push(K_ITEM);
      if (n >= 0 && li->is_task) b.d.nodes[n].task = li->task_mark != ' ';
      break;
    }
    case MD_BLOCK_HR: b.close_implied(); b.add(K_RULE); break;
    case MD_BLOCK_H: b.open(K_HEAD).level = (uint8_t)((MD_BLOCK_H_DETAIL*)detail)->level; break;
    case MD_BLOCK_P: b.open(K_PARA); break;
    case MD_BLOCK_CODE: b.lang = attr_text(((MD_BLOCK_CODE_DETAIL*)detail)->lang); b.open(K_CODE); break;
    case MD_BLOCK_HTML: b.close_implied(); b.html.clear(); b.html_block = true; break;
    case MD_BLOCK_TABLE: { int n = b.push(K_TABLE); b.d.nodes[n].num = (int)((MD_BLOCK_TABLE_DETAIL*)detail)->col_count; b.columns.clear(); break; }
    case MD_BLOCK_TR: b.push(K_ROW); b.column = b.column_was = 0; b.row_start = true; break;
    case MD_BLOCK_TH:
    case MD_BLOCK_TD: {
      b.close_implied();
      b.before = b.d.nodes[b.parent()].last;
      Node& n = b.open(K_CELL);
      n.num = b.column++;
      b.placed = false;
      MD_ALIGN a = ((MD_BLOCK_TD_DETAIL*)detail)->align;
      n.align = a == MD_ALIGN_CENTER ? A_CENTER : a == MD_ALIGN_RIGHT ? A_RIGHT : A_LEFT;
      n.header = t == MD_BLOCK_TH;
      if (n.header) b.columns.push_back(n.align);  // one call for every column, in order
      break;
    }
    default: break;
  }
  return 0;
}

int leave_block(MD_BLOCKTYPE t, void*, void* u) {
  Builder& b = *(Builder*)u;
  switch (t) {
    case MD_BLOCK_QUOTE: case MD_BLOCK_UL: case MD_BLOCK_OL: case MD_BLOCK_LI:
    case MD_BLOCK_TABLE:
      b.pop();
      break;
    case MD_BLOCK_TR: b.end_row(); break;
    case MD_BLOCK_CODE: {
      Node& n = b.d.nodes[b.leaf];
      if (b.d.text.size() > n.off && b.d.text.back() == '\n') b.d.text.pop_back();
      uint32_t len = (uint32_t)b.d.text.size() - n.off;
      b.d.runs.resize(n.run0);
      highlight(lower(b.lang), b.d.text.data() + n.off, len, b.d.runs, n.off);
      if (!b.skip.empty()) n.kind = K_PARA;  // indented script, which would leave an empty box
      b.settle_skip();
      b.close();
      break;
    }
    case MD_BLOCK_HTML:
      b.raw_html(b.html.data(), b.html.size());
      b.html_block = false;
      b.pre = false;
      b.end_text();
      if (b.leaf >= 0) b.close();
      break;
    case MD_BLOCK_H: case MD_BLOCK_P: case MD_BLOCK_TH: case MD_BLOCK_TD:
      b.end_text();
      b.close();
      b.link.clear();
      if (t == MD_BLOCK_TH || t == MD_BLOCK_TD) b.drop_empty_cell();
      break;
    default: break;
  }
  return 0;
}

int enter_span(MD_SPANTYPE t, void* detail, void* u) {
  Builder& b = *(Builder*)u;
  switch (t) {
    case MD_SPAN_EM: b.italic++; break;
    case MD_SPAN_STRONG: b.bold++; break;
    case MD_SPAN_CODE: b.code++; break;
    case MD_SPAN_DEL: b.strike++; break;
    case MD_SPAN_A:
      b.copied += ((MD_SPAN_A_DETAIL*)detail)->href.size + ((MD_SPAN_A_DETAIL*)detail)->title.size;
      b.d.links.push_back(address(b, ((MD_SPAN_A_DETAIL*)detail)->href));
      b.link.push_back((int)b.d.links.size() - 1);
      break;
    case MD_SPAN_IMG:
      b.copied += ((MD_SPAN_IMG_DETAIL*)detail)->src.size + ((MD_SPAN_IMG_DETAIL*)detail)->title.size;
      if (b.img_depth++ == 0) {
        b.put_image({address(b, ((MD_SPAN_IMG_DETAIL*)detail)->src), ""});
        b.img = (int)b.d.images.size() - 1;
      }
      break;
    default: break;
  }
  // MD4C copies a link's address each time the link is used. Stop before a huge one takes minutes.
  return b.copied > (1u << 30);
}

int leave_span(MD_SPANTYPE t, void*, void* u) {
  Builder& b = *(Builder*)u;
  switch (t) {
    case MD_SPAN_EM: Builder::bump(b.italic, true); break;
    case MD_SPAN_STRONG: Builder::bump(b.bold, true); break;
    case MD_SPAN_CODE: Builder::bump(b.code, true); break;
    case MD_SPAN_DEL: Builder::bump(b.strike, true); break;
    case MD_SPAN_A: if (!b.link.empty()) b.link.pop_back(); break;
    case MD_SPAN_IMG: if (--b.img_depth == 0) b.img = -1; break;
    default: break;
  }
  return 0;
}

int on_text(MD_TEXTTYPE t, const MD_CHAR* s, MD_SIZE n, void* u) {
  Builder& b = *(Builder*)u;
  if (s >= b.src && s + n <= b.src_end) {
    b.place_cell(s);
    b.at = s + n;
  }
  if (t != MD_TEXT_HTML) b.flush_span();
  switch (t) {
    case MD_TEXT_NULLCHAR: b.put("\xEF\xBF\xBD", 3); break;
    case MD_TEXT_BR: b.put("\n", 1); break;
    case MD_TEXT_SOFTBR: b.put(" ", 1); break;
    case MD_TEXT_ENTITY: b.entity(s, n); break;
    case MD_TEXT_HTML:
      if (b.html_block) b.html.append(s, n);
      else b.inline_html(s, n);
      break;
    case MD_TEXT_CODE: b.code_text(s, n); break;
    default: b.put(s, n);
  }
  return 0;
}

// Length of a leading '---' block, or 0. An unclosed '---' is an ordinary thematic break.
size_t front_matter(const std::string& s, size_t& body, size_t& body_len) {
  auto fence = [&](size_t at, size_t& after) {
    if (s.compare(at, 3, "---")) return false;
    size_t i = at + 3;
    while (i < s.size() && (s[i] == ' ' || s[i] == '\t' || s[i] == '\r')) i++;
    if (i < s.size() && s[i] != '\n') return false;
    after = std::min(i + 1, s.size());
    return true;
  };
  size_t at;
  if (!fence(0, at)) return 0;
  body = at;
  while (at < s.size()) {
    size_t after;
    if (fence(at, after)) {
      body_len = at - body;
      while (body_len && is_space(s[body + body_len - 1])) body_len--;
      return after;
    }
    at = s.find('\n', at);
    if (at == std::string::npos) return 0;
    at++;
  }
  return 0;
}

}  // namespace

Doc parse(const std::string& src) {
  const std::string md = to_utf8(src);

  Builder b;
  b.d.text.reserve(md.size() + 16);
  b.src = b.at = md.data();
  b.src_end = md.data() + md.size();
  b.add(K_DOC);
  b.stack.push_back(0);

  size_t body = 0, body_len = 0, skip = front_matter(md, body, body_len);
  if (skip && body_len) {
    b.open(K_FRONT);
    on_text(MD_TEXT_CODE, md.data() + body, (MD_SIZE)body_len, &b);
    b.close();
    b.d.front_len = (uint32_t)b.d.text.size();
  }

  MD_PARSER p = {};
  p.flags = MD_FLAG_TABLES | MD_FLAG_STRIKETHROUGH | MD_FLAG_TASKLISTS | MD_FLAG_PERMISSIVEAUTOLINKS;
  p.enter_block = enter_block;
  p.leave_block = leave_block;
  p.enter_span = enter_span;
  p.leave_span = leave_span;
  p.text = on_text;
  md_parse(md.data() + skip, (MD_SIZE)(md.size() - skip), &p, &b);
  bool stopped = b.copied > (1u << 30);
  if (stopped) {
    b.end_text();
    b.close();
    while (b.stack.size() > 1) b.pop();
    b.skip.clear();
    b.link.clear();
    b.align.clear();
    b.img = -1;
    b.open(K_PARA);
    const char note[] = "The rest of this file is not shown. It repeats a very long link too many times.";
    b.put(note, sizeof note - 1);
    b.close();
  }
  b.close();
  return std::move(b.d);
}
