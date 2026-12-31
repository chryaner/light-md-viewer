#include "app.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <unordered_map>

#ifndef VERSION
#define VERSION "dev"
#endif

namespace {

const int WIDTHS[] = {680, 760, 980, 0};
constexpr int PAD = 28, TOP = 56, BOTTOM = 96, BAR = 12;

const Theme LIGHT = {
  false, 0xFFFFFF,
  {0x1F2328, 0x59636E, 0x0969DA, 0xD1D9E0, 0xE4E8ED, 0xF3F4F6, 0xF7F8FA,
   0xD73A49, 0x6F42C1, 0x005CC5, 0x032F62, 0xE36209, 0x6A737D, 0x22863A, 0x22863A, 0xB31D28},
  0xFFF2A8, 0xFFB02E, 0x1F2328, 0xB6D7FB, 0xFBFBFC, 0xECEFF2, 0xDBEAFE, 0xC9D1D9, 0xA8B1BB, 0x32363B, 0xFFFFFF,
};
const Theme DARK = {
  true, 0x0D1117,
  {0xE6EDF3, 0x9198A1, 0x4493F8, 0x3D444D, 0x2A3038, 0x161B22, 0x12171F,
   0xFF7B72, 0xD2A8FF, 0x79C0FF, 0xA5D6FF, 0xFFA657, 0x8B949E, 0x7EE787, 0x7EE787, 0xFFA198},
  0x4D3B0B, 0xD29922, 0x0D1117, 0x1F4B7F, 0x161B22, 0x21262D, 0x12283F, 0x30363D, 0x484F58, 0xD5DCE2, 0x0D1117,
};

int count_width(int font, const std::string& s) { return text_width(font, s.data(), s.size()); }

int mid_baseline(int font, int y, int h) {
  FontMetrics m = font_metrics(font);
  return y + (h - m.ascent - m.descent) / 2 + m.ascent;
}

std::string fit(int font, std::string s, int w) {
  // No glyph is narrower than a pixel or longer than four bytes, which bounds what is worth measuring.
  size_t lo = 0, hi = std::min(s.size(), (size_t)std::max(0, w) * 4 + 4);
  if (hi == s.size() && count_width(font, s) <= w) return s;
  auto whole = [&](size_t n) { while (n && n < s.size() && utf8_cont(s[n])) n--; return n; };
  while (lo < hi) {
    size_t mid = (lo + hi + 1) / 2;
    if (count_width(font, s.substr(0, whole(mid)) + "\xE2\x80\xA6") <= w) lo = mid; else hi = mid - 1;
  }
  return s.substr(0, whole(lo)) + "\xE2\x80\xA6";
}

}  // namespace

const Theme& theme_for(bool dark) { return dark ? DARK : LIGHT; }

// ---------------------------------------------------------------- documents

void App::start(const std::string& s) {
  settings.load(s);
  loaded = settings;
  dark = settings.theme ? settings.theme == 2 : host::system_dark();
}

bool App::open(const std::string& file, bool remember) {
  if (printing) return false;
  std::string full = host::full_path(file), data;
  if (!is_viewable(full)) { host::message("Only .md, .markdown and .txt files can be opened.", true); return false; }
  uint64_t now = host::file_stamp(full);
  if (!host::read_file(full, data)) {
    settings.drop_recent(full);
    opened.erase(std::remove(opened.begin(), opened.end(), full), opened.end());
    gone.push_back(full);
    host::message("Could not open " + full, true);
    return false;
  }
  bool same = full == path;
  if (!path.empty() && !same) {
    int at = (int)top_offset();
    settings.add_place(path, scroll ? at : 0);
    if (remember) { back.push_back({path, at}); forward.clear(); }
  }
  path = full;
  settings.add_recent(full);
  opened.push_back(full);
  rebuild(data, same);
  host::set_title(base_name(full) + " \xE2\x80\x94 Light MD Viewer");
  polling = !host::watch(full);
  stamp = now;
  retry = emptied = asking = again = false;
  host::set_timer(TIMER_FILE, polling ? 1000 : 60);  // it may have changed before the watch began
  return true;
}

void App::rebuild(const std::string& data, bool same) {
  data_seen = data;
  int kept_scroll = scroll;
  uint32_t top = top_offset();
  int into = scroll - y_of(top);
  std::string was = std::move(doc.text);
  // Pictures the new text still has stay up until they are read again, so a reload does not move the page.
  std::unordered_multimap<std::string, Image> old;
  for (size_t i = 0; i < images.size(); i++) if (images[i].handle) old.emplace(doc.images[i].src, images[i]);
  doc = parse(data);
  images.assign(doc.images.size(), Image{});
  if (same) for (size_t i = 0; i < images.size(); i++) {
    auto it = old.find(doc.images[i].src);
    if (it == old.end()) continue;
    images[i] = it->second;
    old.erase(it);
  }
  for (auto& i : old) image_free(i.second);
  next_image = 0;
  folded.clear();
  sel_a = sel_b = 0;
  hover_item = copied = down_link = outline_active = -1;
  if (drag == DRAG_TEXT) drag = NO_DRAG;
  if (!same) { scroll = outline_scroll = 0; front_open = false; }
  relayout(false);
  if (same) {
    changed = std::chrono::steady_clock::now();
    // Stay on the text being read when lines are added or removed above it.
    const std::string& is = doc.text;
    size_t most = std::min(was.size(), is.size()), head = 0, tail = 0, line = std::min(was.find('\n', top), was.size());
    while (head < most && was[head] == is[head]) head++;
    while (tail < most && was[was.size() - 1 - tail] == is[is.size() - 1 - tail]) tail++;
    bool below = line >= head && top >= was.size() - tail && was != is;
    set_scroll(kept_scroll && below ? y_of((uint32_t)(top + is.size() - was.size())) + into : kept_scroll);
    const char* where = "Updated";
    if (was != is && y_of((uint32_t)head) >= scroll + H) where = "Updated below";
    else if (below && scroll) where = "Updated above";
    show_toast(where, 1500);
  } else if (int at = settings.place(path)) {
    go_to((uint32_t)at, 0);
  }
  if (finding) update_find(!same);
  if (!images.empty()) host::set_timer(TIMER_IMAGES, 1);
  host::invalidate();
}

// Asks from another thread: a server that has gone away can take a minute to say so.
void App::check_file() {
  if (path.empty()) return;
  if (asking) { again = true; return; }
  asking = true;
  host::ask_stamp(path, ++request);
}

void App::stamped(int id, uint64_t now) {
  if (!asking || id != request) return;
  asking = false;
  if (printing) return host::set_timer(TIMER_FILE, 1000);
  // Some disks keep time to two seconds, too coarse to tell a second save from the first.
  bool recent = std::chrono::steady_clock::now() - changed < std::chrono::seconds(3);
  if (!now) {
    host::set_title(base_name(path) + " (missing) \xE2\x80\x94 Light MD Viewer");
    retry = true;
  } else if (retry || (recent && !polling) || now != stamp) {
    polling = !host::watch(path);  // the folder may have been replaced too
    stamp = now;
    read_again();
  }
  if (again) host::set_timer(TIMER_FILE, 60);
  else if (retry || polling) host::set_timer(TIMER_FILE, emptied ? 300 : 1000);
  again = false;
}

void App::read_again() {
  std::string data;
  retry = !host::read_file(path, data);
  if (retry) return;  // an editor has it locked
  // Many editors empty the file and then write it. Look twice before showing nothing.
  emptied = data.empty() && !data_seen.empty() && !emptied;
  if (emptied) { retry = true; return; }
  host::set_title(base_name(path) + " \xE2\x80\x94 Light MD Viewer");
  auto lost = std::remove(gone.begin(), gone.end(), path);
  if (lost != gone.end()) {
    gone.erase(lost, gone.end());
    if (menu_open) close_menu();  // its recent files are about to move
    opened.push_back(path);
    settings.add_recent(path);
  }
  if (data != data_seen) rebuild(data, true);
}

void App::navigate(int dir) {
  auto& from = dir < 0 ? back : forward;
  auto& to = dir < 0 ? forward : back;
  if (from.empty()) return;
  auto target = from.back();
  from.pop_back();
  std::string was = path;
  int at = (int)top_offset();
  if (!open(target.first, false)) return;
  to.push_back({was, at});
  go_to((uint32_t)target.second, 0);
}

void App::relayout(bool keep_place) {
  if (!W) return;
  uint32_t at = keep_place && scroll ? top_offset() : 0;
  bool keep = keep_place && scroll > 0;
  int into = keep ? scroll - y_of(at) : 0;
  float s = dpi * std::pow(1.1f, (float)settings.zoom);
  int avail = std::max(px(80), W - side()), preset = WIDTHS[settings.width];
  int column = std::min(avail, preset ? (int)(preset * s) : avail), pad = std::min((int)(PAD * s), column / 8);
  LayoutParams p{side() + (avail - column) / 2 + pad, column - 2 * pad, px(TOP), px(BOTTOM), s, front_open};
  lay = layout(doc, images, p);
  if (drag == DRAG_BOX) drag = NO_DRAG;
  if (keep) set_scroll(y_of(at) + into);
  set_scroll(scroll);
  hover_code = mx >= side() ? hit_code(mx, my) : -1;
  place_buttons();
}

void App::resize(int w, int h, float scale) {
  if (w == W && h == H && scale == dpi) return;
  bool wide = w != W || scale != dpi;
  W = w; H = h; dpi = scale;
  if (menu_open) close_menu();
  if (wide) relayout(true);
  else { set_scroll(scroll); place_buttons(); }
  host::invalidate();
}

// ---------------------------------------------------------------- position

int App::max_scroll() const { return std::max(0, lay.height - H); }

void App::set_scroll(int y) {
  y = std::min(std::max(0, y), max_scroll());
  if (y == scroll) return;
  scroll = y;
  host::invalidate();
}

uint32_t App::top_offset() const {
  for (const Line& l : lay.lines) if (l.y + l.h > scroll && l.frag1 > l.frag0) return lay.frags[l.frag0].off;
  return 0;
}

int App::y_of(uint32_t off) const {
  int best = 0;
  for (const Line& l : lay.lines) {
    if (l.frag1 == l.frag0) continue;
    if (lay.frags[l.frag0].off > off) break;
    best = l.y;
  }
  return best;
}

void App::go_to(uint32_t off, int above) { set_scroll(off ? y_of(off) - above : 0); }

// Returns the fragment under a point. Without `exact`, the nearest one, for dragging a selection.
int App::hit_frag(int x, int y, uint32_t& off, bool exact) const {
  y += scroll;
  const Line* line = nullptr;
  int best = 1 << 30;
  for (const Chunk& ch : lay.chunks) {
    if (exact && (y < ch.y0 || y >= ch.y1)) continue;
    if ((ch.y0 - y) * 8 > best || (y - ch.y1) * 8 > best) continue;
    for (uint32_t i = ch.line0; i < ch.line1; i++) {
      const Line& l = lay.lines[i];
      if (l.frag0 == l.frag1) continue;
      int dy = y < l.y ? l.y - y : y >= l.y + l.h ? y - l.y - l.h + 1 : 0;
      if (exact && dy) continue;
      int sx = l.box >= 0 ? lay.boxes[l.box].scroll : 0;
      int x0 = lay.frags[l.frag0].x - sx, x1 = lay.frags[l.frag1 - 1].x + lay.frags[l.frag1 - 1].w - sx;
      int dx = x < x0 ? x0 - x : x > x1 ? x - x1 : 0;
      int score = dy * 8 + (dy ? 0 : std::min(dx, 7));
      if (score < best || (score == best && dx == 0)) { best = score; line = &l; }
    }
  }
  if (!line) return -1;
  if (line->box >= 0) x += lay.boxes[line->box].scroll;
  for (uint32_t i = line->frag0; i < line->frag1; i++) {
    const Frag& f = lay.frags[i];
    if (x >= f.x + f.w && i + 1 < line->frag1) continue;
    if (exact && (x < f.x || x >= f.x + f.w)) return -1;
    const char* s = doc.text.data() + f.off;
    auto width = [&](uint32_t n) { return f.img >= 0 ? (n ? f.w : 0) : text_width(f.font, s, n); };
    auto whole = [&](uint32_t n) { while (n && n < f.len && utf8_cont(s[n])) n--; return n; };
    uint32_t lo = 0, hi = f.len;
    while (lo < hi) {
      uint32_t mid = lo + (hi - lo + 1) / 2;
      if (width(whole(mid)) <= x - f.x) lo = mid; else hi = mid - 1;
    }
    uint32_t n = whole(lo), next = n + 1;
    while (next < f.len && utf8_cont(s[next])) next++;
    if (n < f.len && x >= f.x + (width(n) + width(next)) / 2) n = next;
    off = f.off + n;
    return (int)i;
  }
  return -1;
}

int App::hit_code(int x, int y) const {
  y += scroll;
  for (size_t i = 0; i < lay.boxes.size(); i++) {
    const Box& b = lay.boxes[i];
    if (doc.nodes[b.node].kind == K_CODE && y >= b.y && y < b.y + b.h && x >= b.x - px(16) && x < b.x + b.w + px(16)) return (int)i;
  }
  return -1;
}

App::Rect App::copy_rect(int i) const {
  const Box& b = lay.boxes[i];
  int font = font_get(false, false, false, px(11)), w = text_width(font, "Copied", 6) + px(18);
  int pad = lay.boxes[i].x + b.w;
  return {pad - w + px(9), b.y - scroll + px(6), w, px(22)};
}

App::Rect App::thumb() const {
  if (lay.height <= H || !H) return {};
  int h = std::max(px(32), (int)((int64_t)H * H / lay.height));
  int y = (int)((int64_t)(H - h) * scroll / std::max(1, max_scroll()));
  return {W - px(BAR), y, px(BAR), h};
}

// ---------------------------------------------------------------- commands

void App::run(Cmd c) {
  static const Cmd widths[] = {C_NARROW, C_DEFAULT, C_WIDE, C_FULL};
  for (int i = 0; i < 4; i++) if (c == widths[i]) { settings.width = i; relayout(true); host::invalidate(); return; }
  if (c >= C_RECENT0) {
    size_t i = c - C_RECENT0;
    if (i < settings.recent.size()) open(std::string(settings.recent[i]));
    return;
  }
  switch (c) {
    case C_OPEN: host::open_dialog(DLG_OPEN, ""); break;
    case C_RELOAD: if (!path.empty()) open(std::string(path)); break;
    case C_PRINT: if (!path.empty()) host::print(); break;
    case C_PDF:
      if (!path.empty()) host::open_dialog(DLG_PDF, path.substr(0, path.find_last_of('.')) + ".pdf");
      break;
    case C_FIND: open_find(); break;
    case C_FIND_NEXT: step_find(1); break;
    case C_FIND_PREV: step_find(-1); break;
    case C_FIND_CLOSE: close_find(); break;
    case C_OUTLINE: settings.outline = !settings.outline; relayout(true); break;
    case C_ZOOM_IN: set_zoom(settings.zoom + 1); break;
    case C_ZOOM_OUT: set_zoom(settings.zoom - 1); break;
    case C_ZOOM_0: set_zoom(0); break;
    case C_SYSTEM: settings.theme = 0; set_theme(); break;
    case C_LIGHT: settings.theme = 1; set_theme(); break;
    case C_DARK: settings.theme = 2; set_theme(); break;
    case C_REGISTER:
    case C_UNREGISTER: {
      std::string msg;
      bool ok = host::register_types(c == C_REGISTER, msg);
      host::message(msg, !ok);
      break;
    }
    case C_CLEAR_RECENT: settings.recent.clear(); settings.places.clear(); opened.clear(); gone.clear(); cleared = true; break;
    case C_ABOUT: host::message("Light MD Viewer " VERSION "\nA read-only Markdown viewer.\n\n\xC2\xA9 2026 Eiliya Raizis, MIT licence.\nParser: MD4C, \xC2\xA9 Martin Mit\xC3\xA1\xC5\xA1, MIT licence.", false); break;
    case C_EXIT: host::quit(); break;
    case C_MENU: menu_open ? close_menu() : open_menu(); break;
    case C_BACK: navigate(-1); break;
    case C_COPY: if (sel_a != sel_b) host::set_clipboard(selected_text()); break;
    case C_ALL: sel_a = front_open ? 0 : doc.front_len; sel_b = (uint32_t)doc.text.size(); break;
    default: break;
  }
  host::invalidate();
}

void App::set_zoom(int z) {
  settings.zoom = std::min(10, std::max(-6, z));
  relayout(true);
  show_toast(std::to_string((int)(100 * std::pow(1.1f, (float)settings.zoom) + 0.5f)) + "%");
}

void App::set_theme() {
  bool now = settings.theme ? settings.theme == 2 : host::system_dark();
  if (now != dark) { dark = now; host::theme_changed(dark); }
  host::invalidate();
}

void App::system_theme_changed() { if (!settings.theme) set_theme(); }

void App::show_toast(const std::string& s, int ms) {
  toast = s;
  host::set_timer(TIMER_TOAST, ms);
  host::invalidate();
}

void App::dialog_result(DialogKind kind, const std::string& file) {
  if (file.empty()) return;
  if (kind == DLG_OPEN) open(file);
  else if (!host::export_pdf(file)) host::message("Could not write " + file, true);
}

void App::follow(const std::string& href) {
  if (href.empty()) return;
  if (href[0] == '#') {
    std::string id = percent_decode(href.substr(1));
    auto it = doc.anchors.find(id);
    if (it == doc.anchors.end()) it = doc.anchors.find(fold(id));
    if (it != doc.anchors.end()) go_to(it->second, px(12));
    return;
  }
  if (is_web_url(href)) { host::open_url(href); return; }
  // Every other scheme is ignored on purpose. The shell would run a file: link to an executable.
  std::string local = resolve_local(dir_name(path), href);
  if (local.empty() || !is_markdown(local)) return;
  size_t hash = href.find('#');
  if (open(local) && hash != std::string::npos) follow(href.substr(hash));
}

void App::copy_code(int b) {
  const Node& n = doc.nodes[lay.boxes[b].node];
  host::set_clipboard(doc.source(n.off, n.off + n.len));
  copied = b;
  host::set_timer(TIMER_COPIED, 1200);
  host::invalidate();
}

std::string App::selected_text(bool tabs) const {
  uint32_t a = std::min(sel_a, sel_b), b = std::min((uint32_t)doc.text.size(), std::max(sel_a, sel_b));
  std::string s = tabs ? doc.source(a, b) : doc.text.substr(a, b - a);
  for (size_t at; (at = s.find("\xEF\xBF\xBC")) != std::string::npos;) s.erase(at, 3);
  while (!s.empty() && s.back() == '\n') s.pop_back();
  return s;
}

// Every document has its own window and they share one settings file, so this window adds its history
// to what the others wrote since it opened, and only the settings it changed itself.
std::string App::closing(const std::string& on_disk) {
  if (!path.empty()) settings.add_place(path, scroll ? (int)top_offset() : 0);
  Settings now;
  now.load(on_disk);
  if (cleared) { now.recent.clear(); now.places.clear(); }
  for (auto& f : gone) now.drop_recent(f);
  if (!on_disk.empty()) {
    if (settings.theme == loaded.theme) settings.theme = now.theme;
    if (settings.width == loaded.width) settings.width = now.width;
    if (settings.zoom == loaded.zoom) settings.zoom = now.zoom;
    if (settings.outline == loaded.outline) settings.outline = now.outline;
  }
  for (auto& f : opened) {
    now.add_recent(f);
    now.add_place(f, settings.place(f));
  }
  now.recent.swap(settings.recent);
  now.places.swap(settings.places);
  return settings.save();
}

// Returns whether the size changed. One small file can hold a huge picture, and a document can name it
// many times, so past a limit no more are read.
bool App::load_image(const std::string& file, Image& slot) {
  int64_t others = -slot.pixels;
  for (const Image& i : images) others += i.pixels;
  if (others >= 200000000) return false;
  Image now;
  image_load(file, now);
  bool moved = now.w != slot.w || now.h != slot.h;
  image_free(slot);
  slot = now;
  return moved;
}

void App::timer(TimerId id) {
  if (id == TIMER_FILE) return check_file();
  if (id == TIMER_TOAST) toast.clear();
  else if (id == TIMER_COPIED) copied = -1;
  else if (id == TIMER_IMAGES) {
    // Images wait until the text is on screen. Remote ones are never fetched: only a path on this
    // machine gets past resolve_local.
    std::string dir = dir_name(path);
    bool moved = false;
    for (int budget = 4; next_image < images.size() && budget; next_image++) {
      std::string file = resolve_local(dir, doc.images[next_image].src);
      if (file.empty()) continue;
      moved |= load_image(file, images[next_image]);
      budget--;
    }
    if (moved) relayout(true);
    if (next_image < images.size()) host::set_timer(TIMER_IMAGES, 1);
  }
  host::invalidate();
}

// ---------------------------------------------------------------- find

void App::open_find() {
  finding = true;
  if (sel_a != sel_b) {
    std::string s = selected_text(false);
    if (s.size() < 100 && s.find('\n') == std::string::npos) query = s;
  }
  update_find(true);
  place_buttons();
}

void App::close_find() {
  finding = false;
  hits.clear();
  place_buttons();
  host::invalidate();
}

void App::update_find(bool from_start) {
  if (folded.empty()) folded = fold(doc.text);
  hits = find_all(folded, query, front_open ? 0 : doc.front_len);
  if (from_start) {
    uint32_t at = top_offset();
    hit = 0;
    while (hit < (int)hits.size() && hits[hit].off < at) hit++;
    if (hit == (int)hits.size()) hit = 0;
    show_match();
  } else if (hit >= (int)hits.size()) {
    hit = 0;
  }
  host::invalidate();
}

void App::step_find(int dir) {
  if (hits.empty()) return;
  hit = (hit + dir + (int)hits.size()) % (int)hits.size();
  show_match();
  host::invalidate();
}

void App::show_match() {
  if (hits.empty()) return;
  uint32_t off = hits[hit].off;
  for (const Line& l : lay.lines) {
    for (uint32_t i = l.frag0; i < l.frag1; i++) {
      const Frag& f = lay.frags[i];
      if (off < f.off || off >= f.off + f.len) continue;
      if (l.y < scroll + px(100) || l.y + l.h > scroll + H - px(20)) set_scroll(l.y - H / 3);
      if (l.box >= 0) {
        Box& b = lay.boxes[l.box];
        int x = f.x + text_width(f.font, doc.text.data() + f.off, off - f.off) - b.x;
        if (x < b.scroll || x > b.scroll + b.w - px(60)) b.scroll = std::min(std::max(0, x - b.w / 3), std::max(0, b.content - b.w));
      }
      return;
    }
  }
}

std::string App::find_status() const {
  if (query.empty()) return "";
  return hits.empty() ? "0/0" : std::to_string(hit + 1) + "/" + std::to_string(hits.size());
}

// ---------------------------------------------------------------- menu and panels

void App::open_menu() {
  bool has = !path.empty();
  menu.clear();
  auto add = [&](std::string label, const char* keys, Cmd cmd, bool enabled = true, bool checked = false) {
    menu.push_back({std::move(label), keys, cmd, enabled, checked, {}});
  };
  add("Open\xE2\x80\xA6", "Ctrl+O", C_OPEN);
  add("Reload", "F5", C_RELOAD, has);
  add("Back", "Alt+Left", C_BACK, !back.empty());
  add("Print\xE2\x80\xA6", "Ctrl+P", C_PRINT, has);
  add("Export as PDF\xE2\x80\xA6", "", C_PDF, has);
  add("", "", C_NONE);
  add("Find", "Ctrl+F", C_FIND, has);
  add("Outline", "Ctrl+Shift+O", C_OUTLINE, true, settings.outline);
  add("Zoom in", "Ctrl+=", C_ZOOM_IN);
  add("Zoom out", "Ctrl+-", C_ZOOM_OUT);
  add("Reset zoom", "Ctrl+0", C_ZOOM_0);
  add("", "", C_NONE);
  add("Follow system theme", "", C_SYSTEM, true, settings.theme == 0);
  add("Light", "", C_LIGHT, true, settings.theme == 1);
  add("Dark", "", C_DARK, true, settings.theme == 2);
  bool sep = false;
  int shown = 0;
  for (size_t i = 0; i < settings.recent.size() && shown < 5; i++) {
    if (settings.recent[i] == path) continue;
    if (!sep) { add("", "", C_NONE); sep = true; }
    add(base_name(settings.recent[i]), "", (Cmd)(C_RECENT0 + i));
    shown++;
  }
  if (sep) add("Clear recent files", "", C_CLEAR_RECENT);
  add("", "", C_NONE);
  add("Add to \xE2\x80\x9COpen with\xE2\x80\x9D for .md", "", C_REGISTER);
  add("Remove from \xE2\x80\x9COpen with\xE2\x80\x9D", "", C_UNREGISTER);
  add("About", "", C_ABOUT);
  add("Exit", "", C_EXIT);

  int w = std::min(px(270), W - px(20)), rows = 0, seps = 0;
  for (auto& i : menu) i.cmd || !i.label.empty() ? rows++ : seps++;
  // A short window gets tighter rows, and below that the menu scrolls.
  int room = H - px(60), row = std::min(px(26), std::max(px(18), (room - seps * px(9) - px(12)) / rows));
  int x = W - w - px(22), y = px(50);
  menu_rect = {x, y, w, rows * row + seps * px(9) + px(12)};
  y += px(6);
  for (auto& i : menu) {
    int h = i.label.empty() ? px(9) : row;
    i.r = {x + px(6), y, w - px(12), h};
    y += h;
  }
  menu_open = true;
  menu_hot = -1;
  host::invalidate();
}

void App::move_menu(int d) {
  int y = std::min(px(50), std::max(std::min(px(50), H - px(8) - menu_rect.h), menu_rect.y + d));
  d = y - menu_rect.y;
  menu_rect.y = y;
  for (auto& i : menu) i.r.y += d;
  host::invalidate();
}

void App::close_menu() { menu_open = false; menu_hot = -1; host::invalidate(); }

void App::place_buttons() {
  buttons.clear();
  int font = font_get(false, false, false, px(11)), h = px(24), y = px(15), right = W - px(27);
  static const struct { const char* label; Cmd cmd; } top[] = {
    {"menu", C_MENU}, {"Full", C_FULL}, {"Wide", C_WIDE}, {"Default", C_DEFAULT}, {"Narrow", C_NARROW}, {"outline", C_OUTLINE}};
  int x = right;
  for (auto& b : top) {
    bool icon = b.cmd == C_MENU || b.cmd == C_OUTLINE;
    int w = icon ? px(30) : text_width(font, b.label, strlen(b.label)) + px(16);
    if (b.cmd == C_FULL || b.cmd == C_OUTLINE) x -= px(5);
    x -= w;
    bool on = (b.cmd == C_OUTLINE && settings.outline) || (b.cmd == C_NARROW && settings.width == 0) || (b.cmd == C_DEFAULT && settings.width == 1) ||
              (b.cmd == C_WIDE && settings.width == 2) || (b.cmd == C_FULL && settings.width == 3);
    buttons.push_back({{x, y, w, h}, b.cmd, icon ? "" : b.label, on});
    x -= px(2);
  }
  if (finding) {
    y = px(63);
    x = right;
    for (Cmd c : {C_FIND_CLOSE, C_FIND_NEXT, C_FIND_PREV}) { x -= px(28); buttons.push_back({{x, y, px(26), h}, c, "", false}); }
    int w = std::min(px(230), x - px(30));
    buttons.push_back({{x - w, y, w, h}, C_FIND_FIELD, "", false});
  }
}

// ---------------------------------------------------------------- input

void App::key(Key k, char ch, int mods) {
  bool ctrl = mods & WITH_CTRL, shift = mods & WITH_SHIFT, alt = mods & WITH_ALT;
  if (menu_open) {
    if (k == KEY_ESC || k == KEY_MENU) { close_menu(); return; }
    if (k == KEY_UP || k == KEY_DOWN) {
      int n = (int)menu.size(), step = k == KEY_DOWN ? 1 : -1;
      int i = menu_hot < 0 ? (step > 0 ? -1 : n) : menu_hot;
      for (int tries = 0; tries < n; tries++) {
        i = (i + step + n) % n;
        if (menu[i].enabled && menu[i].cmd) { menu_hot = i; break; }
      }
      if (menu_hot >= 0) {
        const Rect& r = menu[menu_hot].r;
        if (r.y < px(50)) move_menu(px(56) - r.y);
        else if (r.y + r.h > H - px(8)) move_menu(H - px(14) - r.y - r.h);
      }
      host::invalidate();
      return;
    }
    if (k == KEY_ENTER && menu_hot >= 0) { Cmd c = menu[menu_hot].cmd; close_menu(); run(c); return; }
  }
  if (ctrl && ch) {
    switch (lower(ch)) {
      case 'o': run(shift ? C_OUTLINE : C_OPEN); return;
      case 'f': if (!path.empty()) run(C_FIND); return;
      case 'p': run(C_PRINT); return;
      case 'c': run(C_COPY); return;
      case 'a': if (!finding) run(C_ALL); return;
      case 'v':
        if (finding) { std::string s = host::get_clipboard(); text(s.substr(0, s.find_first_of("\r\n"))); }
        return;
      case 'w': case 'q': run(C_EXIT); return;
      case '=': case '+': run(C_ZOOM_IN); return;
      case '-': run(C_ZOOM_OUT); return;
      case '0': run(C_ZOOM_0); return;
    }
    return;
  }
  if (alt && k == KEY_LEFT) { navigate(-1); return; }
  if (alt && k == KEY_RIGHT) { navigate(1); return; }
  if (finding) {
    if (k == KEY_ENTER) { step_find(shift ? -1 : 1); return; }
    if (k == KEY_ESC) { close_find(); return; }
    if (k == KEY_BACKSPACE) {
      if (ctrl) query.clear();
      while (!query.empty() && utf8_cont(query.back())) query.pop_back();
      if (!query.empty()) query.pop_back();
      update_find(true);
      return;
    }
  }
  int page = std::max(px(40), H - px(60));
  switch (k) {
    case KEY_UP: set_scroll(scroll - px(48)); break;
    case KEY_DOWN: set_scroll(scroll + px(48)); break;
    case KEY_PGUP: set_scroll(scroll - page); break;
    case KEY_PGDN: set_scroll(scroll + page); break;
    case KEY_HOME: set_scroll(0); break;
    case KEY_END: set_scroll(max_scroll()); break;
    case KEY_F5: run(C_RELOAD); break;
    case KEY_MENU: open_menu(); break;
    case KEY_BACKSPACE: navigate(-1); break;
    case KEY_ESC: sel_a = sel_b = 0; host::invalidate(); break;
    default: break;
  }
}

void App::text(const std::string& s) {
  if (!finding) {
    int page = std::max(px(40), H - px(60));
    if (s == " ") set_scroll(scroll + page);
    return;
  }
  if (s.empty() || (unsigned char)s[0] < ' ' || query.size() + s.size() > 256) return;
  query += s;
  update_find(true);
}

void App::mouse_down(int x, int y, int clicks, int) {
  mx = x; my = y;
  if (menu_open) {
    Cmd c = C_NONE;
    bool inside = menu_rect.has(x, y);
    for (auto& i : menu) if (i.r.has(x, y) && i.enabled) c = i.cmd;
    if (inside && !c) return;
    close_menu();
    if (c) run(c);
    if (inside) return;
    for (auto& b : buttons) if (b.cmd == C_MENU && b.r.has(x, y)) return;
  }
  for (auto& b : buttons) if (b.r.has(x, y)) { run(b.cmd); place_buttons(); return; }
  Rect t = thumb();
  if (t.w && x >= W - px(BAR)) {
    if (!t.has(x, y)) set_scroll((int)((int64_t)(y - t.h / 2) * max_scroll() / std::max(1, H - t.h)));
    drag = DRAG_SCROLL;
    drag_from = y;
    drag_base = scroll;
    return;
  }
  if (x < side()) {
    int i = outline_row(y);
    if (i >= 0) go_to(doc.headings[i].off, px(12));
    return;
  }
  if (hover_code >= 0 && hover_code < (int)lay.boxes.size() && copy_rect(hover_code).has(x, y)) { copy_code(hover_code); return; }
  if (lay.has_pill && x >= lay.pill.x && x < lay.pill.x + lay.pill.w && y + scroll >= lay.pill.y && y + scroll < lay.pill.y + lay.pill.h) {
    front_open = !front_open;
    relayout(false);
    if (finding) update_find(false);
    host::invalidate();
    return;
  }
  for (size_t i = 0; i < lay.boxes.size(); i++) {
    const Box& b = lay.boxes[i];
    if (b.content > b.w && x >= b.x && x < b.x + b.w && y + scroll >= b.y + b.h - px(10) && y + scroll < b.y + b.h) {
      drag = DRAG_BOX; drag_box = (int)i; drag_from = x; drag_base = b.scroll;
      return;
    }
  }
  uint32_t off = 0;
  int f = hit_frag(x, y, off, true);
  down_link = f >= 0 ? lay.frags[f].link : -1;
  if (f < 0) hit_frag(x, y, off, false);
  sel_a = sel_b = off;
  if (clicks == 2 && f >= 0) {
    auto word = [&](char c) { return is_alpha(c) || is_digit(c) || c == '_' || (c & 0x80); };
    while (sel_a > 0 && word(doc.text[sel_a - 1])) sel_a--;
    while (sel_b < doc.text.size() && word(doc.text[sel_b])) sel_b++;
    down_link = -1;
  } else if (clicks >= 3) {
    while (sel_a > 0 && doc.text[sel_a - 1] != '\n') sel_a--;
    while (sel_b < doc.text.size() && doc.text[sel_b] != '\n') sel_b++;
    down_link = -1;
  } else {
    drag = DRAG_TEXT;
  }
  host::invalidate();
}

void App::mouse_move(int x, int y) {
  mx = x; my = y;
  switch (drag) {
    case DRAG_SCROLL: set_scroll(drag_base + (int)((int64_t)(y - drag_from) * max_scroll() / std::max(1, H - thumb().h))); return;
    case DRAG_BOX: {
      Box& b = lay.boxes[drag_box];
      b.scroll = std::min(std::max(0, drag_base + (int)((int64_t)(x - drag_from) * b.content / b.w)), b.content - b.w);
      host::invalidate();
      return;
    }
    case DRAG_TEXT: {
      uint32_t off;
      if (y < 0) set_scroll(scroll - px(24));
      if (y > H) set_scroll(scroll + px(24));
      if (hit_frag(x, y, off, false) >= 0 && off != sel_b) { sel_b = off; host::invalidate(); }
      return;
    }
    default: update_hover(x, y);
  }
}

int App::outline_row(int y) const {
  y += outline_scroll - px(44);
  int row = y / px(27);
  return y >= 0 && row < (int)doc.headings.size() ? row : -1;
}

void App::update_hover(int x, int y) {
  Cmd was = hot;
  int code_was = hover_code, item_was = hover_item, menu_was = menu_hot;
  hot = C_NONE;
  hover_item = -1;
  PointerKind cur = CUR_ARROW;
  if (menu_open && menu_rect.has(x, y)) {
    menu_hot = -1;
    for (size_t i = 0; i < menu.size(); i++) if (menu[i].cmd && menu[i].enabled && menu[i].r.has(x, y)) menu_hot = (int)i;
  } else {
    for (auto& b : buttons) if (b.r.has(x, y)) { hot = b.cmd; cur = b.cmd == C_FIND_FIELD ? CUR_TEXT : CUR_HAND; }
    if (!hot && x < side()) {
      hover_item = outline_row(y);
      if (hover_item >= 0) cur = CUR_HAND;
    } else if (!hot && x < W - px(BAR)) {
      hover_code = hit_code(x, y);
      uint32_t off;
      int f = hit_frag(x, y, off, true);
      if (f >= 0) cur = lay.frags[f].link >= 0 ? CUR_HAND : CUR_TEXT;
      if (hover_code >= 0 && copy_rect(hover_code).has(x, y)) cur = CUR_HAND;
      if (lay.has_pill && Rect{lay.pill.x, lay.pill.y - scroll, lay.pill.w, lay.pill.h}.has(x, y)) cur = CUR_HAND;
    }
  }
  host::set_cursor(cur);
  if (was != hot || code_was != hover_code || item_was != hover_item || menu_was != menu_hot) host::invalidate();
}

void App::mouse_up(int x, int y) {
  Drag was = drag;
  drag = NO_DRAG;
  if (was == DRAG_TEXT && sel_a == sel_b && down_link >= 0) {
    uint32_t off;
    int f = hit_frag(x, y, off, true);
    if (f >= 0 && lay.frags[f].link == down_link) follow(std::string(doc.links[down_link]));
  }
  down_link = -1;
}

void App::mouse_leave() {
  if (drag != NO_DRAG) return;
  mx = my = -1;
  hot = C_NONE;
  hover_code = hover_item = -1;
  host::invalidate();
}

void App::wheel(int x, int y, float dx, float dy, int mods) {
  if (mods & WITH_CTRL) { if (dy) set_zoom(settings.zoom + (dy > 0 ? 1 : -1)); return; }
  if (menu_open) { move_menu((int)(dy * px(60))); update_hover(x, y); return; }
  if (mods & WITH_SHIFT) { dx = -dy; dy = 0; }
  if (x < side()) {
    int most = std::max(0, (int)doc.headings.size() * px(27) + px(68) - H);
    outline_scroll = std::min(std::max(0, outline_scroll - (int)(dy * px(81))), most);
    update_hover(x, y);
    host::invalidate();
    return;
  }
  if (dx) {
    for (Box& b : lay.boxes) {
      if (b.content <= b.w || y + scroll < b.y || y + scroll >= b.y + b.h) continue;
      b.scroll = std::min(std::max(0, b.scroll + (int)(dx * px(80))), b.content - b.w);
      host::invalidate();
    }
  }
  if (dy) { set_scroll(scroll - (int)(dy * px(100))); update_hover(x, y); }
}

// ---------------------------------------------------------------- painting

void App::paint_doc(Canvas& c, const Layout& l, const Theme& t, int dx, int dy, int y0, int y1, Rect view, bool screen) {
  auto clip_to = [&](int box) {
    if (box < 0) { c.clip(view.x, view.y, view.w, view.h); return; }
    const Box& b = l.boxes[box];
    int top = std::max(view.y, b.y + dy), bottom = std::min(view.y + view.h, b.y + b.h + dy);
    c.clip(b.x + dx, top, b.w, std::max(0, bottom - top));
  };
  uint32_t s0 = std::min(sel_a, sel_b), s1 = std::max(sel_a, sel_b);
  if (!screen) s0 = s1 = 0;
  int clipped = -1;
  clip_to(-1);
  auto first = std::partition_point(l.chunks.begin(), l.chunks.end(), [&](const Chunk& ch) { return ch.y1 < y0; });
  for (auto ch = first; ch != l.chunks.end() && ch->y0 < y1; ++ch) {
    for (uint32_t i = ch->deco0; i < ch->deco1; i++) {
      const Deco& d = l.decos[i];
      if (d.y + d.h < y0 - 64 || d.y > y1) continue;
      if (d.box != clipped) clip_to(clipped = d.box);
      int x = d.x + dx - (d.box >= 0 ? l.boxes[d.box].scroll : 0), y = d.y + dy;
      Color fill = d.fill == INK_COUNT ? t.bg : t.ink[d.fill], border = d.border == INK_COUNT ? NO_COLOR : t.ink[d.border];
      switch (d.kind) {
        case D_FILL:
          if (border != NO_COLOR) { c.fill(x, y, d.w, d.h, border); c.fill(x + d.arg, y + d.arg, d.w - 2 * d.arg, d.h - 2 * d.arg, fill); }
          else c.fill(x, y, d.w, d.h, fill);
          break;
        case D_ROUND: c.round(x, y, d.w, d.h, d.arg, fill, border); break;
        case D_DISC: c.round(x, y, d.w, d.h, d.w / 2, fill, NO_COLOR); break;
        case D_RING: c.round(x, y, d.w, d.h, d.w / 2, t.bg, border); break;
        case D_SQUARE: c.fill(x, y, d.w, d.h, fill); break;
        case D_CHECK: {
          c.round(x, y, d.w, d.h, d.w / 5, d.arg ? fill : t.bg, d.arg ? fill : border);
          if (d.arg) {
            int u = std::max(1, d.w / 8), n = d.w * 5 / 8, bx = x + d.w / 5, by = y + d.h / 2;
            for (int k = 0; k < n; k++) {
              int down = k < n / 3 ? k : n / 3 - (k - n / 3);
              c.fill(bx + k, by + down - u / 2, u, u + 1, 0xFFFFFF);
            }
          }
          break;
        }
        case D_NUMBER: { std::string s = std::to_string(d.arg) + "."; c.text(d.font, x, y, s.data(), s.size(), fill); break; }
        case D_PILL: {
          bool on = screen && Rect{x, y, d.w, d.h}.has(mx, my);
          c.round(x, y, d.w, d.h, d.h / 2, on ? t.hover : t.bg, border);
          c.text(d.font, x + (d.w - text_width(d.font, "Front matter", 12)) / 2, mid_baseline(d.font, y, d.h), "Front matter", 12, t.ink[I_MUTED]);
          break;
        }
      }
    }
    for (uint32_t i = ch->line0; i < ch->line1; i++) {
      const Line& ln = l.lines[i];
      if (ln.y + ln.h < y0 || ln.y >= y1) continue;
      if (ln.box != clipped) clip_to(clipped = ln.box);
      int sx = ln.box >= 0 ? l.boxes[ln.box].scroll : 0;
      for (uint32_t k = ln.frag0; k < ln.frag1; k++) {
        const Frag& f = l.frags[k];
        const char* s = doc.text.data() + f.off;
        int x = f.x + dx - sx, base = ln.base + dy;
        if (screen && (x > W || x + f.w < 0)) continue;
        FontMetrics m = font_metrics(f.font);
        if (f.code) {
          int pad = m.ascent / 3, up = m.ascent / 8 + 1;
          c.round(x - pad, base - m.ascent - up, f.w + 2 * pad, m.ascent + m.descent + 2 * up, m.ascent / 3, t.ink[I_CODE_BG], NO_COLOR);
        }
        auto mark = [&](uint32_t a, uint32_t b, Color col) {
          a = std::max(a, f.off); b = std::min(b, f.off + f.len);
          if (a >= b) return false;
          int xa = f.img >= 0 ? 0 : text_width(f.font, s, a - f.off), xb = f.img >= 0 ? f.w : text_width(f.font, s, b - f.off);
          c.fill(x + xa, base - m.ascent - m.descent / 3, xb - xa, m.ascent + m.descent + 2 * (m.descent / 3), col);
          return true;
        };
        if (s0 < s1) mark(s0, s1, t.select);
        uint32_t on0 = 0, on1 = 0;
        if (screen && finding && !hits.empty()) {
          auto h = std::partition_point(hits.begin(), hits.end(), [&](const Match& z) { return z.off + z.len <= f.off; });
          for (; h != hits.end() && h->off < f.off + f.len; ++h) {
            bool active = h - hits.begin() == hit;
            mark(h->off, h->off + h->len, active ? t.find_on : t.find_bg);
            if (active) { on0 = std::max(h->off, f.off) - f.off; on1 = std::min(h->off + h->len, f.off + f.len) - f.off; }
          }
        }
        if (f.img >= 0) {
          const Image& im = images[f.img];
          if (im.handle) { c.image(im, x, base - f.h, f.w, f.h); continue; }
          const std::string& alt = doc.images[f.img].alt;
          c.text(f.font, x, base, alt.data() + f.alt, f.alt_len, t.ink[f.link >= 0 ? I_LINK : I_MUTED]);
          continue;
        }
        c.text(f.font, x, base, s, f.len, t.ink[f.ink]);
        if (on1 > on0) c.text(f.font, x + text_width(f.font, s, on0), base, s + on0, on1 - on0, t.find_on_fg);
        if (f.strike) c.fill(x, base - m.ascent / 3, f.w, std::max(1, m.ascent / 14), t.ink[f.ink]);
      }
    }
  }
  if (clipped != -1) clip_to(-1);
}

void App::paint(Canvas& c) {
  const Theme& t = theme_for(dark);
  c.unclip();
  c.fill(0, 0, W, H, t.bg);
  if (path.empty()) {
    int big = font_get(false, true, false, px(24)), small = font_get(false, false, false, px(15));
    const char *a = "Light MD Viewer", *b = "Drop a Markdown file here or press Ctrl+O";
    c.text(big, side() + (W - side() - text_width(big, a, strlen(a))) / 2, H / 2 - px(8), a, strlen(a), t.ink[I_FG]);
    c.text(small, side() + (W - side() - text_width(small, b, strlen(b))) / 2, H / 2 + px(22), b, strlen(b), t.ink[I_MUTED]);
  } else {
    Rect view{side(), 0, W - side(), H};
    paint_doc(c, lay, t, 0, -scroll, scroll, scroll + H, view, true);
    for (const Box& b : lay.boxes) {
      if (b.content <= b.w || b.y + b.h < scroll || b.y > scroll + H) continue;
      int w = std::max(px(24), (int)((int64_t)b.w * b.w / b.content)), x = b.x + (int)((int64_t)(b.w - w) * b.scroll / (b.content - b.w));
      c.round(x, b.y + b.h - scroll - px(7), w, px(5), px(5) / 2, t.scroll, NO_COLOR);
    }
    int code = copied >= 0 ? copied : hover_code;
    if (code >= 0 && code < (int)lay.boxes.size() && doc.nodes[lay.boxes[code].node].kind == K_CODE) {
      Rect r = copy_rect(code);
      int font = font_get(false, false, false, px(11));
      const char* label = copied >= 0 ? "Copied" : "Copy";
      c.round(r.x, r.y, r.w, r.h, px(6), r.has(mx, my) ? t.hover : t.bg, t.ink[I_SOFT]);
      c.text(font, r.x + (r.w - text_width(font, label, strlen(label))) / 2, mid_baseline(font, r.y, r.h), label, strlen(label), t.ink[r.has(mx, my) ? I_FG : I_MUTED]);
    }
  }
  c.unclip();
  if (settings.outline) paint_outline(c, t);
  c.unclip();
  Rect th = thumb();
  if (th.w) c.round(th.x + px(3), th.y + px(3), th.w - px(6), th.h - px(6), px(3), drag == DRAG_SCROLL || th.has(mx, my) ? t.scroll_hot : t.scroll, NO_COLOR);
  paint_panels(c, t);
}

void App::paint_outline(Canvas& c, const Theme& t) {
  int w = side(), row = px(27), big = font_get(false, false, false, px(13)), title = font_get(false, true, false, px(11));
  c.fill(0, 0, w - 1, H, t.bg);
  c.fill(w - 1, 0, 1, H, t.ink[I_SOFT]);
  c.clip(0, 0, w - 1, H);
  c.text(title, px(18), px(30) - outline_scroll, "OUTLINE", 7, t.ink[I_MUTED]);
  if (doc.headings.empty()) { c.text(big, px(18), px(60), "No headings", 11, t.ink[I_MUTED]); return; }
  int active = -1, y = scroll + px(90);
  if (scroll && scroll >= max_scroll()) y = lay.height;
  uint32_t reached = 0;
  for (const Line& l : lay.lines) if (l.y <= y && l.frag1 > l.frag0) reached = std::max(reached, lay.frags[l.frag0].off);
  for (size_t i = 0; i < doc.headings.size(); i++) if (doc.headings[i].off <= reached) active = (int)i;
  if (active != outline_active) {
    outline_active = active;
    int at = px(44) + std::max(0, active) * row;
    if (at < outline_scroll + px(44)) outline_scroll = at - px(44);
    if (at + 2 * row > outline_scroll + H) outline_scroll = std::max(0, at + 2 * row - H);
  }
  for (size_t i = 0; i < doc.headings.size(); i++) {
    const Heading& h = doc.headings[i];
    int ry = px(44) + (int)i * row - outline_scroll;
    if (ry + row < 0 || ry > H) continue;
    bool on = (int)i == active, over = (int)i == hover_item;
    if (on || over) c.round(px(10), ry, w - px(20), row - px(1), px(6), on ? t.accent : t.hover, NO_COLOR);
    int in = px(18) + px(12) * (std::min(h.level, 6) - 1);
    std::string s = fit(big, h.text, w - in - px(16));
    c.text(big, in, mid_baseline(big, ry, row), s.data(), s.size(), t.ink[on || over ? I_FG : I_MUTED]);
  }
}

void App::paint_panels(Canvas& c, const Theme& t) {
  int font = font_get(false, false, false, px(11)), input = font_get(false, false, false, px(13));
  auto panel = [&](int first, int last) {
    int x0 = 1 << 30, x1 = 0, y = 0, h = 0;
    for (int i = first; i < last; i++) { const Rect& r = buttons[i].r; x0 = std::min(x0, r.x); x1 = std::max(x1, r.x + r.w); y = r.y; h = r.h; }
    c.round(x0 - px(5), y - px(5), x1 - x0 + px(10), h + px(10), px(8), t.panel, t.ink[I_SOFT]);
  };
  int n = std::min<int>(6, (int)buttons.size());
  if (!n) return;
  panel(0, n);
  if ((int)buttons.size() > n) panel(n, (int)buttons.size());
  for (auto& b : buttons) {
    const Rect& r = b.r;
    bool over = hot == b.cmd && b.cmd != C_FIND_FIELD, on = b.on || (b.cmd == C_MENU && menu_open);
    Color ink = t.ink[over || on ? I_FG : I_MUTED];
    if (over || on) c.round(r.x, r.y, r.w, r.h, px(6), on ? t.accent : t.hover, NO_COLOR);
    int u = std::max(1, px(1.6f)), cx = r.x + r.w / 2, cy = r.y + r.h / 2;
    if (b.cmd == C_OUTLINE) {
      for (int i = 0; i < 3; i++) c.fill(cx - px(6) + px(2) * i, cy - px(4) + px(4) * i - u / 2, px(12) - px(2) * i, u, ink);
    } else if (b.cmd == C_MENU) {
      int s = std::max(2, px(3));
      for (int i = -1; i <= 1; i++) c.round(cx + i * px(5) - s / 2, cy - s / 2, s, s, s / 2, ink, NO_COLOR);
    } else if (b.cmd == C_FIND_PREV || b.cmd == C_FIND_NEXT) {
      int k = px(4);
      for (int i = 0; i <= k; i++) {
        int yy = b.cmd == C_FIND_NEXT ? cy + k / 2 - i : cy - k / 2 + i;
        c.fill(cx - i, yy, 1, u, ink);
        c.fill(cx + i, yy, 1, u, ink);
      }
    } else if (b.cmd == C_FIND_CLOSE) {
      int k = px(4);
      for (int i = -k; i <= k; i++) { c.fill(cx + i, cy + i, 1, u, ink); c.fill(cx + i, cy - i, 1, u, ink); }
    } else if (b.cmd == C_FIND_FIELD) {
      std::string st = find_status();
      int sw = count_width(font, st), room = r.w - sw - px(20), x = r.x + px(6), base = mid_baseline(input, r.y, r.h);
      c.text(font, r.x + r.w - sw - px(6), mid_baseline(font, r.y, r.h), st.data(), st.size(), t.ink[I_MUTED]);
      c.clip(x, r.y, room, r.h);
      if (query.empty()) c.text(input, x + px(3), base, "Find", 4, t.ink[I_MUTED]);
      int qw = count_width(input, query), shift = std::max(0, qw - room + px(3));
      c.text(input, x - shift, base, query.data(), query.size(), t.ink[I_FG]);
      c.fill(x - shift + qw + 1, r.y + px(5), std::max(1, px(1)), r.h - px(10), t.ink[I_FG]);
      c.unclip();
    } else {
      c.text(font, r.x + (r.w - text_width(font, b.label, strlen(b.label))) / 2, mid_baseline(font, r.y, r.h), b.label, strlen(b.label), ink);
    }
  }
  if (menu_open) {
    c.round(menu_rect.x, menu_rect.y, menu_rect.w, menu_rect.h, px(8), t.panel, t.ink[I_BORDER]);
    int small = font_get(false, false, false, std::min(px(12), menu.front().r.h * 3 / 4));
    for (size_t i = 0; i < menu.size(); i++) {
      const Item& m = menu[i];
      if (m.label.empty()) { c.fill(m.r.x + px(4), m.r.y + m.r.h / 2, m.r.w - px(8), 1, t.ink[I_SOFT]); continue; }
      if ((int)i == menu_hot) c.round(m.r.x, m.r.y, m.r.w, m.r.h, px(5), t.accent, NO_COLOR);
      int base = mid_baseline(small, m.r.y, m.r.h), kw = count_width(small, m.keys);
      if (m.checked) c.round(m.r.x + px(8), m.r.y + m.r.h / 2 - px(3), px(6), px(6), px(3), t.ink[I_LINK], NO_COLOR);
      std::string s = fit(small, m.label, m.r.w - kw - px(40));
      c.text(small, m.r.x + px(22), base, s.data(), s.size(), t.ink[m.enabled ? I_FG : I_BORDER]);
      c.text(small, m.r.x + m.r.w - kw - px(8), base, m.keys.data(), m.keys.size(), t.ink[m.enabled ? I_MUTED : I_BORDER]);
    }
  }
  if (!toast.empty()) {
    int tf = font_get(false, false, false, px(12)), w = count_width(tf, toast) + px(28), h = px(28), x = side() + (W - side() - w) / 2, y = H - px(28) - h;
    c.round(x, y, w, h, h / 2, t.toast, NO_COLOR);
    c.text(tf, x + px(14), mid_baseline(tf, y, h), toast.data(), toast.size(), t.toast_fg);
  }
}

// ---------------------------------------------------------------- paper

void App::paginate(int w, int h, float scale) {
  for (; next_image < images.size(); next_image++) {
    std::string file = resolve_local(dir_name(path), doc.images[next_image].src);
    if (!file.empty() && !images[next_image].handle) load_image(file, images[next_image]);
  }
  paper = layout(doc, images, {0, w, 0, 0, scale, front_open, true});
  paper_h = h;
  pages.clear();
  // Cut between lines. A heading is not left alone at the foot of a page.
  std::vector<int> cuts;
  bool after_heading = false;
  for (const Chunk& ch : paper.chunks) {
    if (!after_heading) cuts.push_back(ch.y0);
    after_heading = ch.heading;
    for (uint32_t i = ch.line0 + 1; i < ch.line1; i++) if (paper.lines[i].y >= paper.lines[i - 1].y + paper.lines[i - 1].h) cuts.push_back(paper.lines[i].y);
  }
  std::sort(cuts.begin(), cuts.end());
  int at = 0;
  while (at < paper.height && pages.size() < 5000) {
    int end = at + h;
    if (end < paper.height) {
      auto it = std::upper_bound(cuts.begin(), cuts.end(), end);
      if (it != cuts.begin() && *(it - 1) > at) end = *(it - 1);
    }
    pages.push_back({at, end});
    at = end;
  }
  if (pages.empty()) pages.push_back({0, h});
}

void App::paint_page(Canvas& c, int i) {
  auto p = pages[i];
  paint_doc(c, paper, LIGHT, 0, -p.first, p.first, p.second, {0, 0, 1 << 14, p.second - p.first}, false);
}
