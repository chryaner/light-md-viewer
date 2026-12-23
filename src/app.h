#pragma once
#include <chrono>
#include <string>
#include <vector>

#include "layout.h"
#include "util.h"

// The viewer itself, with no operating system in it. A platform feeds it events, gives it a Canvas
// when it asks to be painted, and implements `host`.

enum Key { KEY_NONE, KEY_UP, KEY_DOWN, KEY_LEFT, KEY_RIGHT, KEY_PGUP, KEY_PGDN, KEY_HOME, KEY_END, KEY_ENTER, KEY_ESC,
           KEY_BACKSPACE, KEY_DELETE, KEY_F5, KEY_MENU };
enum Mod { WITH_CTRL = 1, WITH_SHIFT = 2, WITH_ALT = 4 };
enum PointerKind { CUR_ARROW, CUR_TEXT, CUR_HAND };
enum TimerId { TIMER_IMAGES = 1, TIMER_TOAST, TIMER_COPIED, TIMER_FILE, TIMER_COUNT };
enum DialogKind { DLG_OPEN, DLG_PDF };

namespace host {
void invalidate();
void set_title(const std::string& utf8);
void set_cursor(PointerKind c);
void set_timer(TimerId id, int ms);
void open_dialog(DialogKind kind, const std::string& suggested);  // answers through App::dialog_result
void open_url(const std::string& url);
void set_clipboard(const std::string& utf8);
std::string get_clipboard();
bool watch(const std::string& path);           // sets TIMER_FILE on a change. False if changes may go unreported
uint64_t file_stamp(const std::string& path);  // differs once the file has changed, 0 if it is not there
void ask_stamp(const std::string& path, int id);  // the same from another thread, answers through App::stamped
bool system_dark();
void theme_changed(bool dark);
void message(const std::string& text, bool error);
void print();
bool export_pdf(const std::string& path);
bool register_types(bool on, std::string& message);
void quit();
bool read_file(const std::string& path, std::string& out);
bool write_file(const std::string& path, const std::string& data);
std::string settings_path();
std::string full_path(const std::string& path);
}  // namespace host

struct Settings {
  int theme = 0;       // 0 system, 1 light, 2 dark
  int width = 1;       // index into the width presets
  int zoom = 0;        // steps from 100%
  bool outline = false;
  int win[4] = {0, 0, 0, 0};
  bool maximized = false;
  std::vector<std::string> recent;
  std::vector<std::pair<std::string, int>> places;  // reading position per file, newest first

  void load(const std::string& data);
  std::string save() const;
  void add_recent(const std::string& path);
  void drop_recent(const std::string& path);
  void add_place(const std::string& path, int offset);
  int place(const std::string& path) const;
};

struct Theme {
  bool dark;
  Color bg, ink[INK_COUNT];
  Color find_bg, find_on, find_on_fg, select, panel, hover, accent, scroll, scroll_hot, toast, toast_fg;
};
const Theme& theme_for(bool dark);

struct App {
  Settings settings;
  Doc doc;
  std::vector<Image> images;
  Layout lay;
  std::string path;
  bool dark = false;
  bool printing = false;  // the save dialog of a PDF printer runs the message loop: the document must not change under it

  void start(const std::string& settings_text);
  bool open(const std::string& file, bool remember = true);
  void resize(int w, int h, float scale);
  void paint(Canvas& c);
  void key(Key k, char ch, int mods);
  void text(const std::string& utf8);
  void mouse_down(int x, int y, int clicks, int mods);
  void mouse_move(int x, int y);
  void mouse_up(int x, int y);
  void mouse_leave();
  void wheel(int x, int y, float dx, float dy, int mods);
  void timer(TimerId id);
  void check_file();
  void stamped(int id, uint64_t now);
  void dialog_result(DialogKind kind, const std::string& path);
  void system_theme_changed();
  void navigate(int dir);
  std::string closing(const std::string& on_disk);  // settings to store

  // Paper: a second layout at printer resolution, always light.
  void paginate(int page_w, int page_h, float scale);
  int page_count() const { return (int)pages.size(); }
  void paint_page(Canvas& c, int page);

  int scroll_y() const { return scroll; }
  const std::string& toast_text() const { return toast; }
  std::string top_line() const { uint32_t o = top_offset(); return doc.text.substr(o, doc.text.find('\n', o) - o); }
  std::string find_status() const;
  std::string selected_text(bool tabs = true) const;

 private:
  struct Rect { int x, y, w, h; bool has(int px, int py) const { return px >= x && py >= y && px < x + w && py < y + h; } };
  enum Cmd { C_NONE, C_OPEN, C_RELOAD, C_PRINT, C_PDF, C_FIND, C_OUTLINE, C_ZOOM_IN, C_ZOOM_OUT, C_ZOOM_0, C_SYSTEM, C_LIGHT, C_DARK,
             C_REGISTER, C_UNREGISTER, C_CLEAR_RECENT, C_ABOUT, C_EXIT, C_MENU, C_NARROW, C_DEFAULT, C_WIDE, C_FULL,
             C_FIND_PREV, C_FIND_NEXT, C_FIND_CLOSE, C_FIND_FIELD, C_BACK, C_COPY, C_ALL, C_RECENT0 = 100 };
  struct Button { Rect r; Cmd cmd; const char* label; bool on; };
  struct Item { std::string label, keys; Cmd cmd; bool enabled, checked; Rect r; };

  int px(float css) const { return (int)(css * dpi + 0.5f); }
  int side() const { return settings.outline ? px(240) : 0; }
  int max_scroll() const;
  void relayout(bool keep_place);
  void rebuild(const std::string& data, bool same);
  void read_again();
  void set_scroll(int y);
  uint32_t top_offset() const;
  int y_of(uint32_t off) const;
  void go_to(uint32_t off, int above);
  void run(Cmd c);
  void set_zoom(int z);
  void set_theme();
  void place_buttons();
  void open_menu();
  void close_menu();
  void move_menu(int d);
  bool load_image(const std::string& file, Image& slot);
  int outline_row(int y) const;
  void open_find();
  void close_find();
  void update_find(bool from_start);
  void step_find(int dir);
  void show_match();
  void show_toast(const std::string& s, int ms = 800);
  void follow(const std::string& href);
  void copy_code(int node);
  int hit_frag(int x, int y, uint32_t& off, bool exact) const;
  int hit_code(int x, int y) const;
  Rect copy_rect(int box) const;
  Rect thumb() const;
  void paint_doc(Canvas& c, const Layout& l, const Theme& t, int dx, int dy, int y0, int y1, Rect view, bool screen);
  void paint_outline(Canvas& c, const Theme& t);
  void paint_panels(Canvas& c, const Theme& t);
  void update_hover(int x, int y);

  int W = 0, H = 0, scroll = 0;
  float dpi = 1;
  std::vector<Button> buttons;
  std::vector<Item> menu;
  Rect menu_rect{};
  bool menu_open = false;
  int menu_hot = -1;
  Cmd hot = C_NONE;

  bool finding = false;
  std::string query, folded;
  std::vector<Match> hits;
  int hit = 0;

  uint32_t sel_a = 0, sel_b = 0;
  bool front_open = false;
  enum Drag { NO_DRAG, DRAG_TEXT, DRAG_SCROLL, DRAG_BOX, DRAG_OUTLINE } drag = NO_DRAG;
  int drag_from = 0, drag_base = 0, drag_box = -1;
  int down_link = -1;
  int mx = -1, my = -1, hover_code = -1, hover_item = -1, copied = -1;
  int outline_scroll = 0, outline_active = -1;
  std::string toast;
  size_t next_image = 0;
  std::string data_seen;
  uint64_t stamp = 0;
  int request = 0;
  bool polling = false, retry = false, emptied = false, asking = false, again = false;
  std::chrono::steady_clock::time_point changed;
  Settings loaded;
  std::vector<std::string> opened, gone;
  bool cleared = false;
  std::vector<std::pair<std::string, int>> back, forward;

  Layout paper;
  std::vector<std::pair<int, int>> pages;
  int paper_h = 0;
};
