// Unit tests, plus a headless renderer that needs no window:
//   tests                              run the tests
//   tests --shot in.md out W H [ops]   draw the app to an image (.bmp on Windows, .png on Linux)
//   tests --bench in.md                time parsing, layout and painting
//   tests --fuzz N in.md...            throw N damaged documents at everything (see fuzz.sh)
// ops are words: down:N end outline find:TEXT enter theme:1|2 zoom:N width:N click:X,Y move:X,Y drag:X,Y,X,Y menu

#include <chrono>
#include <clocale>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>

#include "../src/app.h"

#ifdef _WIN32
#include "../src/win.h"
#else
#include "../src/linux.h"
#endif

static int due[TIMER_COUNT];
static int asked = 0, last_id = 0;
static bool locked = false, remote = false;
static std::string clip, opened_url, last_message, last_title;
static bool slurp(const std::string& p, std::string& out) {
  FILE* f = fopen(p.c_str(), "rb");
  if (!f) return false;
  char buf[65536];
  out.clear();
  for (size_t n; (n = fread(buf, 1, sizeof buf, f)) > 0;) out.append(buf, n);
  fclose(f);
  return true;
}

namespace host {
void invalidate() {}
void set_title(const std::string& s) { last_title = s; }
void set_cursor(PointerKind) {}
void set_timer(TimerId id, int ms) { due[id] = ms; }
void open_dialog(DialogKind, const std::string&) {}
void open_url(const std::string& u) { opened_url = u; }
void set_clipboard(const std::string& s) { clip = s; }
std::string get_clipboard() { return clip; }
bool watch(const std::string&) { return !remote; }
uint64_t file_stamp(const std::string& p) {
  static uint64_t n = 1;
  return std::filesystem::exists(p) ? ++n : 0;
}
void ask_stamp(const std::string&, int id) { asked++; last_id = id; }
bool system_dark() { return false; }
void theme_changed(bool) {}
void message(const std::string& s, bool) { last_message = s; }
void print() {}
bool export_pdf(const std::string&) { return false; }
bool register_types(bool, std::string&) { return true; }
void quit() {}
bool read_file(const std::string& p, std::string& out) { return !locked && slurp(p, out); }
bool write_file(const std::string&, const std::string&) { return true; }
std::string settings_path() { return ""; }
std::string full_path(const std::string& p) { return p; }
}  // namespace host

static void look(App& a) {
  a.timer(TIMER_FILE);
  a.stamped(last_id, host::file_stamp(a.path));
}

static int failed = 0, ran = 0;
#define CHECK(x) do { ran++; if (!(x)) { failed++; printf("%s:%d: %s\n", __FILE__, __LINE__, #x); } } while (0)

static std::string leaf(const Doc& d, Kind k, int nth = 0) {
  for (const Node& n : d.nodes) if (n.kind == k && nth-- == 0) return d.text.substr(n.off, n.len);
  return "(none)";
}

static int count(const Doc& d, Kind k) {
  int n = 0;
  for (const Node& x : d.nodes) n += x.kind == k;
  return n;
}

static void test_util() {
  CHECK(fold("AbÇЖ") == "abçж");
  CHECK(fold("İ").size() == 2);
  auto m = find_all(fold("Zebra zebra ZEBRA"), "zEbRa", 0);
  CHECK(m.size() == 3 && m[2].off == 12);
  CHECK(find_all("aaaa", "aa", 0).size() == 2);
  CHECK(find_all("a.b axb", "a.b", 0).size() == 1);
  CHECK(find_all("abc", "", 0).empty());
  CHECK(slugify("Hello, World!") == "hello-world");
  CHECK(slugify("C++ & Rust") == "c--rust");
  CHECK(slugify("Größe") == "größe");
  CHECK(percent_decode("a%20b%zz") == "a b%zz");
  CHECK(is_web_url("https://a.b/c") && is_web_url("HTTP://x"));
  CHECK(!is_web_url("javascript:alert(1)") && !is_web_url("file:///c:/x.exe") && !is_web_url("https://a b"));
  CHECK(is_viewable("x.MD") && is_viewable("a.txt") && !is_viewable("a.md.exe") && !is_viewable(".md"));

  // A reference that would leave the machine must never become a path.
  for (const char* bad : {"//host/x.png", "\\\\host\\x.png", "/\\host/x.png", "\\/host/x", "%5C%5Chost%5Cx.png", "%2F%2Fhost/x",
                          "file://host/x.png", "http://h/x.png", "data:image/png;base64,AA", "", "#frag", "a%00.png"})
    CHECK(resolve_local("C:\\docs", std::string(bad)) == "");
#ifdef _WIN32
  CHECK(resolve_local("C:\\docs", "img/a%20b.png?x#y") == "C:\\docs\\img/a b.png");
  CHECK(resolve_local("C:\\docs", "/root.png") == "C:/root.png");
  CHECK(resolve_local("C:\\docs", "file:///D:/a.png") == "D:/a.png");
  CHECK(resolve_local("\\\\srv\\share", "/x.png") == "");
#else
  CHECK(resolve_local("/docs", "img/a%20b.png?x#y") == "/docs/img/a b.png");
  CHECK(resolve_local("/docs", "/root.png") == "/root.png");
  CHECK(resolve_local("/docs", "/net/host/x.png") == "" && resolve_local("/docs", "a/../../net/host/x.png") == "");
  CHECK(resolve_local("/docs", "a/../b.md") == "/docs/a/../b.md");
  CHECK(resolve_local("/net/host/docs", "x.png") == "/net/host/docs/x.png");
#endif
}

static void test_parse() {
  Doc d = parse("# One\n\ntext **bold** `code` [l](http://x)\n\n# One\n");
  CHECK(d.headings.size() == 2 && d.anchors.count("one") && d.anchors.count("one-1"));
  CHECK(leaf(d, K_PARA) == "text bold code l");
  CHECK(d.links.size() == 1 && d.links[0] == "http://x");

  d = parse("---\ntitle: x\n---\n# H\n");
  CHECK(leaf(d, K_FRONT) == "title: x" && leaf(d, K_HEAD) == "H" && d.front_len == 9);
  d = parse("\xEF\xBB\xBF---\r\na: 1\r\n---\r\nbody");
  CHECK(leaf(d, K_FRONT) == "a: 1" && leaf(d, K_PARA) == "body");
  d = parse("---\n\nnot closed\n");
  CHECK(count(d, K_FRONT) == 0 && count(d, K_RULE) == 1);

  d = parse("- [x] a\n- [ ] b\n  - c\n");
  CHECK(count(d, K_ITEM) == 3 && leaf(d, K_PARA, 2) == "c");
  int done = 0, open = 0;
  for (auto& n : d.nodes) { done += n.task == 1; open += n.task == 0; }
  CHECK(done == 1 && open == 1);

  d = parse("|a|b|\n|-|:-:|\n|1|2|\n");
  CHECK(count(d, K_CELL) == 4 && leaf(d, K_CELL, 3) == "2");
  auto cell = [&](const char* text) { for (auto& n : d.nodes) if (n.kind == K_CELL && d.text.substr(n.off, n.len) == text) return n.num * 10 + n.align; return -1; };
  d = parse("|a|b|c|d|\n|-|-|:-:|-:|\n|1||3|4|\n||2||**y**|\n5||`7`|8\n|| |e\\|f|g|\n");
  CHECK(cell("1") == 0 && cell("3") == 21 && cell("4") == 32 && cell("2") == 10 && cell("y") == 32);
  CHECK(cell("5") == 0 && cell("7") == 21 && cell("8") == 32 && cell("e|f") == 21 && cell("g") == 32);
  d = parse("|a|b|\n|-|-|\n|1||extra|\n");
  CHECK(cell("extra") == 20);
  d = parse("|a|b|\r|-|-|\r|1|2|\r|3|4|\r");
  CHECK(cell("2") == 10 && cell("4") == 10);
  d = parse("|a|b|\n|-|-|\n|[x](a.md \"a\\|b\")|y|\n");
  CHECK(cell("x") == 0 && cell("y") == 10);
  d = parse("```js\nlet x = 1;\n\n```\n");
  CHECK(leaf(d, K_CODE) == "let x = 1;\n" && d.runs[0].tok == T_KEYWORD);
  d = parse("a &amp; b &copy; &#65; &bogus;");
  CHECK(leaf(d, K_PARA) == "a & b \xC2\xA9 A &bogus;");

  d = parse("<h1 align=\"center\"><img src=\"a.png\" width=\"26\"> Title</h1>\n\npara\n");
  CHECK(d.images.size() == 1 && d.images[0].w == 26 && d.headings.size() == 1 && d.headings[0].text == "Title");
  d = parse("x <b>y</b><br>z <script>alert(1)</script>\n\n<script>\nevil()\n</script>\n\n<!-- hidden -->\n");
  CHECK(leaf(d, K_PARA).find("y\nz") != std::string::npos && d.text.find("evil") == std::string::npos && d.text.find("hidden") == std::string::npos);
  d = parse("- item\n  <div>in</div>\n- next <i>it</i>\n");
  CHECK(d.text.find("next it") != std::string::npos);
  d = parse("![alt *t*](p.png)");
  CHECK(d.images.size() == 1 && d.images[0].alt == "alt t");

  CHECK(leaf(parse("caf\xE9"), K_PARA) == "caf\xC3\xA9");
  CHECK(leaf(parse(std::string("\xFF\xFEh\0i\0", 6)), K_PARA) == "hi");

  parse(std::string(200000, '>'));
  parse(std::string(50000, '['));
  parse(std::string("\xFF\xFE\x00\x80 # \xC0", 9));
  std::string nested;
  for (int i = 0; i < 2000; i++) nested += std::string(i * 2 % 4000, ' ') + "- x\n";
  Doc deep = parse(nested);
  std::vector<Image> none;
  layout(deep, none, {0, 300, 0, 0, 1, false});
}

static void test_settings() {
  Settings s;
  s.load("theme 2\nzoom 99\nwindow 1 2 800 600\nrecent /a b.md\njunk\nplace 40 /a b.md\r\nwidth x\n");
  CHECK(s.theme == 2 && s.zoom == 0 && s.width == 1 && s.win[2] == 800);
  CHECK(s.recent.size() == 1 && s.recent[0] == "/a b.md" && s.place("/a b.md") == 40);
  Settings t;
  t.load(s.save());
  CHECK(t.save() == s.save());
  for (int i = 0; i < 20; i++) s.add_recent("/f" + std::to_string(i));
  s.add_recent("/f15");
  CHECK(s.recent.size() == 10 && s.recent[0] == "/f15");
}

static void put_file(const char* name, const std::string& s) {
  FILE* f = fopen(name, "wb");
  if (!f) { printf("cannot write %s\n", name); exit(1); }
  fwrite(s.data(), 1, s.size(), f);
  fclose(f);
}

// The tests write files. They do it in a folder of their own.
struct Scratch {
  std::filesystem::path was, dir;
  Scratch() {
    std::error_code e;
    was = std::filesystem::current_path(e);
    dir = std::filesystem::temp_directory_path(e) / ("lmv-tests-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    if (!std::filesystem::create_directory(dir, e)) { puts("no temporary folder"); exit(1); }
    std::filesystem::current_path(dir, e);
  }
  ~Scratch() {
    std::error_code e;
    std::filesystem::current_path(was, e);
    std::filesystem::remove_all(dir, e);
  }
};

static std::string bmp(int w, int h) {
  std::string s(54, 0), row((w * 3 + 3) / 4 * 4, '\x80');
  auto put = [&](int at, uint32_t v) { for (int i = 0; i < 4; i++) s[at + i] = (char)(v >> 8 * i); };
  s[0] = 'B'; s[1] = 'M'; s[26] = 1; s[28] = 24;
  put(2, (uint32_t)(54 + row.size() * h)); put(10, 54); put(14, 40); put(18, w); put(22, h);
  for (int i = 0; i < h; i++) s += row;
  return s;
}

// Each of these once crashed, froze or lost something.
static void test_regressions() {
  Doc d = parse("<script>\nfor (i=0;i<n;i++) f(i);\n</script>\n\nafter\n");
  CHECK(leaf(d, K_PARA) == "after");
  d = parse("one <script> two\n\nafter\n");
  CHECK(leaf(d, K_PARA, 1) == "after");
  d = parse("<div>\n<style>\n.a { }\n\n.b { color: blue }\n\n    .c { }\n</style>\n</div>\n\nafter\n");
  CHECK(d.text.find("blue") == std::string::npos && d.text.find("after") != std::string::npos && count(d, K_CODE) == 0);
  d = parse("one <script> x\n\nafter\n\ntwo <script> y\n\nvisible\n");
  CHECK(d.text.find("after") != std::string::npos && d.text.find("visible") != std::string::npos);
  d = parse("<div>\n<style>\n.a { }\n\n    .b { }\n    </style>\n\nvisible\n");
  CHECK(d.text.find("visible") != std::string::npos && d.text.find(".b") == std::string::npos);
  d = parse("<div>\n<script>\na;\n\n    s = \"</script\" + 1;\n\nhidden\n</script>\n</div>\n\nvisible\n");
  CHECK(d.text.find("visible") != std::string::npos && d.text.find("hidden") == std::string::npos);
  d = parse("a <img\nsrc=\"l.png\"\nwidth=\"20\"> b <!-- x\ny > z --> c");
  CHECK(d.images.size() == 1 && d.images[0].w == 20 && leaf(d, K_PARA) == "a \xEF\xBF\xBC b  c");
  d = parse("<a href=\"http://x/?a=1&amp;b=2\">s</a> <img src=x alt=\"Q&amp;A\">");
  CHECK(d.links[0] == "http://x/?a=1&b=2" && d.images[0].alt == "Q&A");
  d = parse("text\n\n<div id=\"top\"></div>\n\nnext\n\n<h2 id=\"install\">Installation</h2>\n");
  CHECK(d.anchors.count("top") && d.text.compare(d.anchors["top"], 4, "next") == 0 && d.text.compare(d.anchors["install"], 7, "Install") == 0);
  CHECK(fold("Č Š Ł Ő") == "č š ł ő" && slugify("Český") == "český");

  for (const char* md : {"```\na:\n\tb\tc\n\t\td\n```\n", "- x\n  ```\n  a:\n  \tb\tc\n  \t\td\n  ```\n", "\ta:\n\t\tb\tc\n\t\t\td\n"}) {
    d = parse(md);
    for (const Node& n : d.nodes) if (n.kind == K_CODE) {
      std::string s = d.source(n.off, n.off + n.len);
      while (!s.empty() && s.back() == '\n') s.pop_back();
      if (md[0] == '-') CHECK(s.find("b\tc") != std::string::npos);  // here a tab straddles the list's own indentation
      else CHECK(s == "a:\n\tb\tc\n\t\td");
      CHECK(d.text.substr(n.off, n.len).find('\t') == std::string::npos);
    }
  }

  std::vector<Image> none(1);
  std::string words;
  for (int i = 0; i < 60; i++) words += "word ";
  Layout l = layout(parse("![" + words + "](x.png)"), none, {0, 300, 0, 0, 1, false});
  CHECK(l.lines.size() > 3);
  for (const Frag& f : l.frags) CHECK(f.x + f.w <= 300);
  std::string head = "|", rule = "|";
  for (int i = 0; i < 30; i++) { head += "identifier_number_" + std::to_string(i) + "|"; rule += "-|"; }
  l = layout(parse(head + "\n" + rule + "\n" + head + "\n"), none, {0, 800, 0, 0, 1, false, true});
  CHECK(l.boxes.empty());
  for (const Deco& c : l.decos) CHECK(c.x + c.w <= 805);

  auto t = std::chrono::steady_clock::now();
  std::string many;
  for (int i = 0; i < 50000; i++) many += "# a\n";
  CHECK(parse(many).headings.size() == 50000);
  many = "[a]: <http://x/" + std::string(200000, 'y') + ">\n\n";
  for (int i = 0; i < 2000; i++) many += "[a]\n";
  size_t held = 0;
  for (auto& s : parse(many).links) held += s.size();
  CHECK(held < (17 << 20));
  many = "[a]: /" + std::string(1 << 20, 'y') + "\n\nfirst\n\n> - ";
  for (int i = 0; i < 3000; i++) many += "**[a]** ";
  d = parse(many);
  CHECK(d.text.find("first") == 0 && d.text.find("The rest of this file is not shown") != std::string::npos);
  many = "[x](data:image/png;base64," + std::string(17 << 20, 'A') + ") [y](z.md)\n";
  d = parse(many);
  CHECK(d.links.size() == 2 && d.links[1] == "z.md");
  many = "x <a title=\"\n";
  for (int i = 0; i < 200000; i++) many += "a>\n";
  parse(many + "\">\n");
  many = "|";
  for (int i = 0; i < 128; i++) many += "a|";
  many += "\n|";
  for (int i = 0; i < 128; i++) many += "-|";
  for (int i = 0; i < 50000; i++) many += "\n|";
  d = parse(many + "\n|p||q|\n");
  CHECK(d.nodes.size() < 600000 && d.nodes.back().kind == K_CELL && d.nodes.back().num == 2);
  l = layout(d, none, {0, 800, 0, 0, 1, false});
  CHECK(!l.frags.empty() && d.text.size() < 600000);
  for (int i = 0; i < 20000; i++) many += "\n|p";
  CHECK(layout(parse(many), none, {0, 800, 0, 0, 1, false}).decos.size() < 1100000);

  put_file("t_long.md", "# " + std::string(50000, 'a') + "\n\n" + std::string(200000, 'b') + "\n\na");
  App a;
  a.start("outline 1\n");
  a.resize(900, 700, 1);
  a.open("t_long.md");
#ifdef _WIN32
  WinCanvas c;
#else
  CairoCanvas c;
#endif
  c.size(900, 700);
  a.paint(c);
  std::string marks = "a";
  for (int i = 0; i < 20000; i++) marks += "\xCC\x81";
  put_file("t_long.md", marks);
  look(a);
  a.mouse_down(800, 65, 1, 0);
  a.mouse_up(800, 65);
  marks = "a";
  for (int i = 0; i < 20000; i++) marks += "&#x301;";
  CHECK(parse(marks).text.size() < 200);
  marks = "\xFF\xFE" + std::string("a\0", 2);
  for (int i = 0; i < 20000; i++) marks += "\x01\x03";
  CHECK(parse(marks).text.size() < 200);
  CHECK(std::chrono::steady_clock::now() - t < std::chrono::seconds(15));

  // A file that shrinks under a resting pointer or a held scrollbar.
  std::string big;
  for (int i = 0; i < 40; i++) big += "## h" + std::to_string(i) + "\n\n";
  put_file("t_live.md", big);
  a.open("t_live.md");
  a.mouse_move(50, 44 + 27 * 20);
  put_file("t_live.md", "# only\n");
  look(a);
  a.mouse_down(50, 44 + 27 * 20, 1, 0);
  a.mouse_up(50, 44 + 27 * 20);
  std::string wide = "```\n" + std::string(3000, 'x') + "\n```\n";
  put_file("t_live.md", wide);
  look(a);
  for (int y = 60; y < 200; y++) {
    a.mouse_down(500, y, 1, 0);
    a.mouse_move(520, y);
    put_file("t_live.md", "gone\n");
    look(a);
    a.mouse_move(560, y);
    a.mouse_up(560, y);
    put_file("t_live.md", wide);
    look(a);
  }

  // Pictures above the reader do not move the page when the file is saved.
  put_file("p.bmp", bmp(40, 600));
  std::string doc = "![](p.bmp)\n\n![](p.bmp)\n\n";
  for (int i = 0; i < 100; i++) doc += "Paragraph\n\n";
  put_file("t_live.md", "x\n");
  look(a);
  put_file("t_pics.md", doc);
  a.open("t_pics.md");
  a.timer(TIMER_IMAGES);
  a.wheel(450, 300, 0, -15, 0);
  int at = a.scroll_y();
  put_file("t_pics.md", doc + "more\n");
  look(a);
  CHECK(a.scroll_y() == at);
  a.timer(TIMER_IMAGES);
  CHECK(a.scroll_y() == at && a.images[0].h == 600);
  put_file("huge.bmp", bmp(4000, 2000));
  Image im;
  CHECK(image_load("huge.bmp", im) && im.w == 4000 && im.h == 2000 && im.pixels == 3200 * 1600);
  image_free(im);

  // Lines added above leave the text being read where it is on screen.
  std::string lines, extra;
  for (int i = 0; i < 200; i++) lines += "Line " + std::to_string(i) + "\n\n";
  for (int i = 0; i < 30; i++) extra += "New " + std::to_string(i) + "\n\n";
  put_file("t_live.md", lines);
  a.open("t_live.md");
  a.wheel(450, 300, 0, -20, 0);
  at = a.scroll_y();
  int tall = a.lay.height;
  put_file("t_live.md", extra + lines);
  look(a);
  CHECK(a.lay.height > tall && a.scroll_y() - at == a.lay.height - tall && a.toast_text() == "Updated above");
  at = a.scroll_y();
  put_file("t_live.md", extra + lines + extra);
  look(a);
  CHECK(a.scroll_y() == at && a.toast_text() == "Updated below");

  // An editor that empties the file before writing it, or keeps it locked for a while.
  put_file("t_live.md", "");
  look(a);
  CHECK(a.scroll_y() == at && due[TIMER_FILE] == 300);
  put_file("t_live.md", extra + lines);
  look(a);
  CHECK(a.scroll_y() == at);
  put_file("t_live.md", "");
  look(a);
  look(a);
  CHECK(a.doc.text.empty());
  put_file("t_live.md", "written\n");
  locked = true;
  due[TIMER_FILE] = 0;
  look(a);
  CHECK(due[TIMER_FILE] == 1000 && last_title.find("missing") == std::string::npos);
  locked = false;
  look(a);
  CHECK(a.doc.text.find("written") != std::string::npos);

  // A line that begins like the one above it is still the line being read.
  a.wheel(450, 300, 0, 500, 0);
  put_file("t_live.md", lines);
  look(a);
  a.wheel(450, 300, 0, -10, 0);
  std::string reading = a.top_line();
  at = a.scroll_y();
  std::string more = lines;
  more.insert(more.find(reading + "\n"), "Line\n\n");
  put_file("t_live.md", more);
  look(a);
  CHECK(a.scroll_y() > at && a.top_line() == reading);

  // A server that does not answer: nothing piles up, and a late answer about another file is ignored.
  int before = asked;
  a.timer(TIMER_FILE);
  a.timer(TIMER_FILE);
  CHECK(asked == before + 1);
  a.stamped(last_id - 1, 0);
  CHECK(last_title.find("missing") == std::string::npos);
  a.stamped(last_id, 0);
  CHECK(last_title.find("missing") != std::string::npos && due[TIMER_FILE] == 60);
  look(a);
  CHECK(last_title.find("missing") == std::string::npos);

  // Nothing may replace the document while its pages are being printed.
  a.printing = true;
  put_file("t_live.md", "short\n");
  look(a);
  CHECK(!a.open("t_one.md") && a.top_line() == reading);
  a.printing = false;
  look(a);
  CHECK(a.doc.text.find("short") == 0);

  // A folder that reports nothing is looked at every second.
  remote = true;
  a.open("t_live.md");
  put_file("t_live.md", "polled\n");
  due[TIMER_FILE] = 0;
  look(a);
  CHECK(a.doc.text.find("polled") != std::string::npos && due[TIMER_FILE] == 1000);
  remote = false;

  // F5 while an editor is replacing the file.
  App r;
  r.start("");
  r.resize(900, 700, 1);
  r.open("t_pics.md");
  remove("t_pics.md");
  CHECK(!r.open("t_pics.md"));
  put_file("t_pics.md", doc);
  look(r);
  r.wheel(450, 300, 0, -5, 0);
  std::string kept = r.closing("");
  CHECK(kept.find("recent t_pics.md") != std::string::npos && kept.find("place ") != std::string::npos);

  // Windows share one settings file. One that changed nothing must not undo what another did.
  App one, two;
  one.start("theme 0\nwidth 1\nrecent /old.md\n");
  two.start("theme 0\nwidth 1\nrecent /old.md\n");
  CHECK(!two.open("/old.md"));
  std::string disk = one.closing("theme 2\nwidth 3\nrecent /old.md\n");
  CHECK(disk.find("theme 2\nwidth 3") == 0);
  CHECK(two.closing(disk).find("/old.md") == std::string::npos);
}

static void test_app() {
  std::string long_text = "# Top\n\ncopy me\n\n";
  for (int i = 0; i < 200; i++) long_text += "Paragraph " + std::to_string(i) + (i % 50 == 0 ? " zebra" : "") + "\n\n";
  put_file("t_one.md", long_text + "## End\n");
  put_file("t_two.md", "zebra zebra zebra [up](t_one.md#end) <a href=\"calc.exe\">x</a>\n\n```\ncopy\n```\n");
  App a;
  a.start("");
  a.resize(900, 700, 1);
  CHECK(a.open("t_one.md") && last_title.find("t_one.md") == 0);
  a.key(KEY_NONE, 'f', WITH_CTRL);
  for (const char* c : {"z", "e", "b"}) a.text(c);
  CHECK(a.find_status() == "1/4");
  a.key(KEY_ENTER, 0, 0);
  CHECK(a.find_status() == "2/4" && a.scroll_y() > 0);
  a.key(KEY_ENTER, 0, WITH_SHIFT);
  a.key(KEY_ENTER, 0, WITH_SHIFT);
  CHECK(a.find_status() == "4/4");
  a.key(KEY_BACKSPACE, 0, WITH_CTRL);
  for (const char* c : {"c", "o", "p", "y"}) a.text(c);
  CHECK(a.find_status() == "1/1");
  a.key(KEY_ESC, 0, 0);

  a.key(KEY_END, 0, 0);
  int end = a.scroll_y();
  put_file("t_one.md", long_text + "## End\n\nmore\n");
  look(a);
  CHECK(a.scroll_y() == end);
  CHECK(a.open("t_two.md") && a.scroll_y() == 0);
  a.navigate(-1);
  CHECK(a.path == "t_one.md" && a.scroll_y() > 0);
  a.navigate(1);
  CHECK(a.path == "t_two.md");
  a.key(KEY_NONE, 'a', WITH_CTRL);
  a.key(KEY_NONE, 'c', WITH_CTRL);
  CHECK(clip.find("zebra zebra zebra up x") == 0);
  CHECK(!a.open("t_one.exe") && a.path == "t_two.md");
  std::string saved = a.closing("recent /other.md\n");
  CHECK(saved.find("recent t_two.md\nrecent t_one.md\nrecent /other.md") != std::string::npos);
  a.paginate(600, 800, 1);
  CHECK(a.page_count() == 1);
  a.open("t_one.md");
  a.paginate(600, 800, 1);
  CHECK(a.page_count() > 5);
}

static void drive(App& a, int argc, char** argv) {
  for (int i = 0; i < argc; i++) {
    std::string op = argv[i], v;
    size_t c = op.find(':');
    if (c != std::string::npos) { v = op.substr(c + 1); op.resize(c); }
    int n[4] = {atoi(v.c_str())};
    sscanf(v.c_str(), "%d,%d,%d,%d", n, n + 1, n + 2, n + 3);
    if (op == "down") a.wheel(450, 300, 0, (float)-atof(v.c_str()), 0);
    else if (op == "end") a.key(KEY_END, 0, 0);
    else if (op == "outline") a.key(KEY_NONE, 'o', WITH_CTRL | WITH_SHIFT);
    else if (op == "menu") a.key(KEY_MENU, 0, 0);
    else if (op == "enter") a.key(KEY_ENTER, 0, 0);
    else if (op == "find") { a.key(KEY_NONE, 'f', WITH_CTRL); a.text(v); }
    else if (op == "zoom") a.wheel(450, 300, 0, (float)n[0], WITH_CTRL);
    else if (op == "move") a.mouse_move(n[0], n[1]);
    else if (op == "click") { a.mouse_move(n[0], n[1]); a.mouse_down(n[0], n[1], 1, 0); a.mouse_up(n[0], n[1]); }
    else if (op == "drag") { a.mouse_down(n[0], n[1], 1, 0); a.mouse_move(n[2], n[3]); a.mouse_up(n[2], n[3]); }
  }
}

static int shot(int argc, char** argv) {
  App a;
  std::string set;
  float scale = 1;
  for (int i = 4; i < argc; i++) {
    if (!strncmp(argv[i], "theme:", 6)) set += "theme " + std::string(argv[i] + 6) + "\n";
    if (!strncmp(argv[i], "width:", 6)) set += "width " + std::string(argv[i] + 6) + "\n";
    if (!strncmp(argv[i], "scale:", 6)) scale = (float)atof(argv[i] + 6);
  }
  a.start(set);
  int w = atoi(argv[2]), h = atoi(argv[3]);
  a.resize(w, h, scale);
  if (strcmp(argv[0], "-") && !a.open(argv[0])) { puts(last_message.c_str()); return 1; }
  a.timer(TIMER_IMAGES);
  a.timer(TIMER_IMAGES);
  drive(a, argc - 4, argv + 4);
#ifdef _WIN32
  WinCanvas c;
  c.size(w, h);
  a.paint(c);
  GdiFlush();
  BITMAPFILEHEADER fh = {0x4D42, (DWORD)(54 + w * h * 4), 0, 0, 54};
  BITMAPINFOHEADER ih = {40, w, -h, 1, 32, BI_RGB};
  FILE* f = fopen(argv[1], "wb");
  if (!f) return 1;
  fwrite(&fh, 14, 1, f);
  fwrite(&ih, 40, 1, f);
  fwrite(c.bits, 4, (size_t)w * h, f);
  fclose(f);
#else
  CairoCanvas c;
  c.size(w, h);
  a.paint(c);
  if (cairo_surface_write_to_png(c.surface, argv[1])) return 1;
#endif
  return 0;
}

static int bench(const char* file) {
  using clock = std::chrono::steady_clock;
  auto ms = [](clock::time_point a) { return std::chrono::duration<double, std::milli>(clock::now() - a).count(); };
  std::string s;
  if (!slurp(file, s)) return 1;
  auto t = clock::now();
  Doc d = parse(s);
  printf("%zu bytes: parse %.2f ms", s.size(), ms(t));
  std::vector<Image> im(d.images.size());
  t = clock::now();
  Layout l = layout(d, im, {28, 704, 56, 96, 1, false});
  printf(", first layout %.2f ms", ms(t));
  t = clock::now();
  l = layout(d, im, {28, 704, 56, 96, 1, false});
  printf(", again %.2f ms", ms(t));
  App a;
  a.start("");
  a.resize(900, 800, 1);
  a.open(file);
#ifdef _WIN32
  WinCanvas c;
#else
  CairoCanvas c;
#endif
  c.size(900, 800);
  a.paint(c);
  t = clock::now();
  for (int i = 0; i < 50; i++) { a.wheel(400, 400, 0, -3, 0); a.paint(c); }
  printf(", scroll frame %.2f ms\n", ms(t) / 50);
  return 0;
}

static int fuzz(int rounds, int argc, char** argv) {
  static const char* bits[] = {"[", "](", "![", "`", "```\n", "|", "\n|-|-|\n", "> ", "- ", "\n\n", "<", ">", "<div align=center>", "</div>", "<h1>",
                               "</h1>", "<img src=\"x\" width=\"9999\">", "&#x1F600;", "**", "_", "~~", "\xF0\x9F\x91\xA8\xE2\x80\x8D", "\xC3", "\xFF",
                               "---\n", "    ", "\t", "1. ", "<pre>", "<a href=x>", "<script>", "<!--", "\r\n", "- [x] "};
  srand(1);
  std::vector<std::string> seeds(argc);
  for (int i = 0; i < argc; i++) if (!slurp(argv[i], seeds[i])) return 1;
  Scratch scratch;
  for (int r = 0; r < rounds; r++) {
    std::string s = seeds[rand() % argc];
    if (s.size() > 20000) s = s.substr(rand() % (s.size() - 20000), 20000);
    for (int n = 1 + rand() % 40; n--;) {
      size_t at = rand() % (s.size() + 1);
      if (rand() % 3 == 0) s.erase(at, rand() % 60);
      else if (rand() % 2) s.insert(at, bits[rand() % (sizeof bits / sizeof *bits)]);
      else s.insert(at, s.substr(rand() % (s.size() + 1), rand() % 80));
    }
    put_file("t_fuzz.md", s);
    App a;
    a.start(rand() % 2 ? "outline 1\n" : "theme 2\nwidth 3\n");
    a.resize(200 + rand() % 1500, 100 + rand() % 900, 0.5f + rand() % 4);
    a.open("t_fuzz.md");
#ifdef _WIN32
    WinCanvas c;
#else
    CairoCanvas c;
#endif
    c.size(900, 700);
    for (int i = 0; i < 12; i++) {
      int x = rand() % 900, y = rand() % 700;
      switch (rand() % 7) {
        case 0: a.mouse_down(x, y, 1 + rand() % 3, 0); a.mouse_move(y, x); a.mouse_up(y, x); break;
        case 1: a.wheel(x, y, (float)(rand() % 5 - 2), (float)(rand() % 9 - 4), 0); break;
        case 2: a.key(KEY_NONE, 'f', WITH_CTRL); a.text("e"); a.key(KEY_ENTER, 0, 0); break;
        case 3: a.wheel(x, y, 0, 1, WITH_CTRL); break;
        case 4: a.key(KEY_END, 0, 0); a.mouse_move(x, y); break;
        case 5: a.resize(200 + rand() % 900, 100 + rand() % 700, 1); break;
        case 6: a.key(KEY_NONE, 'a', WITH_CTRL); a.selected_text(); break;
      }
      a.paint(c);
    }
    a.paginate(500 + rand() % 500, 700, 1);
    for (int i = 0; i < a.page_count(); i++) a.paint_page(c, i);
  }
  remove("t_fuzz.md");
  printf("%d rounds\n", rounds);
  return 0;
}

int main(int argc, char** argv) {
  if (argc > 3 && !strcmp(argv[1], "--fuzz")) return fuzz(atoi(argv[2]), argc - 3, argv + 3);
  if (argc > 5 && !strcmp(argv[1], "--shot")) return shot(argc - 2, argv + 2);
  if (argc > 2 && !strcmp(argv[1], "--bench")) return bench(argv[2]);
#ifndef _WIN32
  setlocale(LC_CTYPE, "C.UTF-8");
#endif
  Scratch scratch;
  test_util();
  test_parse();
  test_settings();
  test_app();
  test_regressions();
  printf("%d checks, %d failed\n", ran, failed);
  return failed != 0;
}
