#include <fcntl.h>
#include <langinfo.h>
#include <limits.h>
#include <poll.h>
#include <spawn.h>
#include <sys/inotify.h>
#include <sys/stat.h>
#include <sys/vfs.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <clocale>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <thread>

#include "app.h"
#include "linux.h"

#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/Xresource.h>
#include <X11/Xutil.h>
#include <X11/cursorfont.h>
#include <X11/keysym.h>
#include <cairo-pdf.h>
#include <cairo-xlib.h>

extern char** environ;

constexpr double PI = 3.14159265358979323846;

static App app;
static CairoCanvas screen;
static Display* dpy;
static Window win;
static cairo_surface_t* target;
static int W = 900, H = 800;
static bool dirty = true, running = true, smoke = false;
static double due[TIMER_COUNT];
static int stamps[2] = {-1, -1};  // a pipe from the threads of ask_stamp
static int notify_fd = -1, notify_wd = -1;
static std::string watched, clip;
static Atom A_DELETE, A_CLIPBOARD, A_UTF8, A_TARGETS, A_URI, A_SELECTION;
static Atom A_ENTER, A_POSITION, A_STATUS, A_DROP, A_FINISHED, A_COPY;

static double now_ms() {
  timespec t;
  clock_gettime(CLOCK_MONOTONIC, &t);
  return t.tv_sec * 1000.0 + t.tv_nsec / 1e6;
}

static std::string env(const char* name) { const char* v = getenv(name); return v ? v : ""; }

// ---------------------------------------------------------------- other programs

// Arguments go over as a list. No shell ever sees a file name.
static pid_t spawn(std::vector<std::string> args, int* out) {
  std::vector<char*> argv;
  for (auto& a : args) argv.push_back(&a[0]);
  argv.push_back(nullptr);
  int fd[2] = {-1, -1};
  if (out && pipe2(fd, O_CLOEXEC)) return -1;
  posix_spawn_file_actions_t fa;
  posix_spawn_file_actions_init(&fa);
  if (out) posix_spawn_file_actions_adddup2(&fa, fd[1], 1);
  posix_spawn_file_actions_addopen(&fa, 2, "/dev/null", O_WRONLY, 0);
  pid_t pid = -1;
  int err = posix_spawnp(&pid, argv[0], &fa, nullptr, argv.data(), environ);
  posix_spawn_file_actions_destroy(&fa);
  if (out) {
    close(fd[1]);
    if (err) close(fd[0]);
    else *out = fd[0];
  }
  return err ? -1 : pid;
}

static bool installed(const char* name) {
  std::string path = env("PATH");
  for (size_t at = 0; at <= path.size();) {
    size_t e = std::min(path.find(':', at), path.size());
    if (access((path.substr(at, e - at) + "/" + name).c_str(), X_OK) == 0) return true;
    at = e + 1;
  }
  return false;
}

struct Pipe {
  int fd = -1;
  std::string text;
  bool pump() {  // true once the program has finished
    char buf[4096];
    ssize_t n = read(fd, buf, sizeof buf);
    if (n > 0) { text.append(buf, n); return false; }
    close(fd);
    fd = -1;
    while (!text.empty() && (text.back() == '\n' || text.back() == '\r')) text.pop_back();
    return true;
  }
};
static Pipe dialog, scheme;
static DialogKind dialog_kind;
static int desktop_dark = -1;

// ---------------------------------------------------------------- host

static std::string config_dir(const char* var, const char* fallback) {
  std::string d = env(var);
  return d.empty() || d[0] != '/' ? env("HOME") + fallback : d;
}

static bool make_dirs(const std::string& dir) {
  for (size_t i = 1; i <= dir.size(); i++)
    if (i == dir.size() || dir[i] == '/') mkdir(dir.substr(0, i).c_str(), 0755);
  return access(dir.c_str(), W_OK) == 0;
}

static void draw_icon(cairo_t* cr, int size) {
  double k = size / 256.0;
  cairo_scale(cr, k, k);
  const double r = 46, lo = 18 + r, hi = 238 - r;
  cairo_new_path(cr);
  cairo_arc(cr, hi, lo, r, -PI / 2, 0);
  cairo_arc(cr, hi, hi, r, 0, PI / 2);
  cairo_arc(cr, lo, hi, r, PI / 2, PI);
  cairo_arc(cr, lo, lo, r, PI, 1.5 * PI);
  cairo_set_source_rgb(cr, 0.035, 0.36, 0.76);
  cairo_fill(cr);

  // Same outlines as build/icon.svg.
  static const double letter[][2] = {{44, 178}, {44, 78}, {70, 78}, {98, 114}, {126, 78}, {152, 78}, {152, 178}, {126, 178}, {126, 120}, {98, 155}, {70, 120}, {70, 178}};
  static const double arrow[][2] = {{196, 78}, {196, 134}, {220, 134}, {185, 178}, {150, 134}, {174, 134}, {174, 78}};
  cairo_set_source_rgb(cr, 1, 1, 1);
  for (auto& p : letter) cairo_line_to(cr, p[0], p[1]);
  cairo_fill(cr);
  for (auto& p : arrow) cairo_line_to(cr, p[0], p[1]);
  cairo_fill(cr);
}

namespace host {

void invalidate() { dirty = true; }
void quit() { running = false; }
void set_timer(TimerId id, int ms) { due[id] = now_ms() + ms; }

void set_title(const std::string& s) {
  XChangeProperty(dpy, win, XInternAtom(dpy, "_NET_WM_NAME", False), A_UTF8, 8, PropModeReplace, (const unsigned char*)s.data(), (int)s.size());
  XStoreName(dpy, win, s.c_str());
}

void set_cursor(PointerKind c) {
  static Cursor made[3];
  static int now = -1;
  static const unsigned shapes[] = {XC_left_ptr, XC_xterm, XC_hand2};
  if (c == now) return;
  if (!made[c]) made[c] = XCreateFontCursor(dpy, shapes[c]);
  XDefineCursor(dpy, win, made[c]);
  now = c;
}

void message(const std::string& s, bool error) {
  if (smoke) { fprintf(stderr, "%s\n", s.c_str()); exit(1); }
  if (installed("zenity")) spawn({"zenity", error ? "--warning" : "--info", "--no-markup", "--title=Light MD Viewer", "--text=" + s}, nullptr);
  else if (installed("kdialog")) spawn({"kdialog", error ? "--sorry" : "--msgbox", s}, nullptr);
  else fprintf(stderr, "%s\n", s.c_str());
}

void open_url(const std::string& url) { spawn({"xdg-open", url}, nullptr); }

void open_dialog(DialogKind kind, const std::string& suggested) {
  if (dialog.fd >= 0) return;
  std::vector<std::string> a;
  if (installed("zenity")) {
    a = {"zenity", "--file-selection"};
    if (kind == DLG_OPEN) { a.push_back("--file-filter=Markdown | *.md *.markdown *.txt"); a.push_back("--file-filter=All files | *"); }
    else { a.push_back("--save"); a.push_back("--confirm-overwrite"); a.push_back("--filename=" + suggested); }
  } else if (installed("kdialog")) {
    if (kind == DLG_OPEN) a = {"kdialog", "--getopenfilename", ".", "*.md *.markdown *.txt"};
    else a = {"kdialog", "--getsavefilename", suggested, "*.pdf"};
  } else {
    struct stat st;
    if (kind == DLG_PDF && lstat(suggested.c_str(), &st) == 0) message(suggested + " already exists.", true);
    else if (kind == DLG_PDF) { if (export_pdf(suggested)) message("Wrote " + suggested, false); }
    else message("Install zenity or kdialog to choose files, or drop one on the window.", true);
    return;
  }
  dialog_kind = kind;
  dialog.text.clear();
  spawn(a, &dialog.fd);
}

void set_clipboard(const std::string& s) { clip = s; XSetSelectionOwner(dpy, A_CLIPBOARD, win, CurrentTime); }

static std::string take_property(Atom prop) {
  Atom type;
  int fmt;
  unsigned long n, left;
  unsigned char* data = nullptr;
  std::string out;
  if (XGetWindowProperty(dpy, win, prop, 0, 1 << 20, True, AnyPropertyType, &type, &fmt, &n, &left, &data) == Success && data) {
    if (fmt == 8) out.assign((char*)data, n);
    XFree(data);
  }
  return out;
}

std::string get_clipboard() {
  if (XGetSelectionOwner(dpy, A_CLIPBOARD) == win) return clip;
  XConvertSelection(dpy, A_CLIPBOARD, A_UTF8, A_SELECTION, win, CurrentTime);
  XEvent e;
  for (double end = now_ms() + 500; now_ms() < end; usleep(2000)) {
    XSync(dpy, False);
    if (XCheckTypedWindowEvent(dpy, win, SelectionNotify, &e)) return e.xselection.property ? take_property(A_SELECTION) : "";
  }
  return "";
}

static void check_soon() {
  double at = now_ms() + 60;
  if (!due[TIMER_FILE] || due[TIMER_FILE] > at) due[TIMER_FILE] = at;
}

bool watch(const std::string& path) {
  if (notify_fd < 0) notify_fd = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
  if (notify_fd < 0) return false;
  if (notify_wd >= 0) inotify_rm_watch(notify_fd, notify_wd);
  // The folder rather than the file: editors that save by renaming replace the file being watched.
  notify_wd = inotify_add_watch(notify_fd, dir_name(path).c_str(), IN_CLOSE_WRITE | IN_MOVED_TO | IN_MOVED_FROM | IN_CREATE | IN_DELETE | IN_MODIFY | IN_MOVE_SELF);
  watched = base_name(path);
  // A link can point into another folder, and network folders do not report what others write.
  struct stat st;
  struct statfs fs;
  if (notify_wd < 0 || lstat(path.c_str(), &st) || S_ISLNK(st.st_mode) || statfs(path.c_str(), &fs)) return false;
  for (unsigned remote : {0x6969u /* NFS */, 0xFF534D42u /* CIFS */, 0xFE534D42u /* SMB2 */, 0x65735546u /* FUSE */, 0x01021997u /* 9P */})
    if ((unsigned)fs.f_type == remote) return false;
  return true;
}

uint64_t file_stamp(const std::string& path) {
  struct stat st;
  if (stat(path.c_str(), &st)) return 0;
  uint64_t h = 1;
  for (uint64_t v : {(uint64_t)st.st_mtim.tv_sec, (uint64_t)st.st_mtim.tv_nsec, (uint64_t)st.st_ctim.tv_sec, (uint64_t)st.st_ctim.tv_nsec,
                     (uint64_t)st.st_ino, (uint64_t)st.st_size}) h = (h ^ v) * 0x100000001B3;
  return h | 1;
}

void ask_stamp(const std::string& path) {
  std::thread([path] {
    auto* answer = new std::pair<std::string, uint64_t>(path, file_stamp(path));
    if (write(stamps[1], &answer, sizeof answer) != sizeof answer) delete answer;
  }).detach();
}

bool read_file(const std::string& path, std::string& out) {
  int fd = open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NONBLOCK);
  if (fd < 0) return false;
  struct stat st;
  bool ok = fstat(fd, &st) == 0 && S_ISREG(st.st_mode) && st.st_size < (1 << 30);
  if (ok) {
    out.resize((size_t)st.st_size);
    size_t at = 0;
    for (ssize_t n; at < out.size() && (n = read(fd, &out[at], out.size() - at)) > 0;) at += (size_t)n;
    out.resize(at);
  }
  close(fd);
  return ok;
}

bool write_file(const std::string& path, const std::string& data) {
  std::string tmp = path + ".tmp";
  FILE* f = fopen(tmp.c_str(), "wb");
  if (!f) return false;
  bool ok = fwrite(data.data(), 1, data.size(), f) == data.size();
  ok = fclose(f) == 0 && ok;
  return ok && rename(tmp.c_str(), path.c_str()) == 0;
}

std::string settings_path() {
  std::string d = config_dir("XDG_CONFIG_HOME", "/.config") + "/light-md-viewer";
  return make_dirs(d) ? d + "/settings.txt" : "";
}

std::string full_path(const std::string& p) {
  char buf[PATH_MAX];
  return realpath(p.c_str(), buf) ? buf : p;
}

bool system_dark() {
  if (desktop_dark >= 0) return desktop_dark == 1;
  if (lower(env("GTK_THEME")).find("dark") != std::string::npos) return true;
  std::string s;
  read_file(config_dir("XDG_CONFIG_HOME", "/.config") + "/gtk-3.0/settings.ini", s);
  s = lower(s);
  return s.find("prefer-dark-theme=1") != std::string::npos || s.find("prefer-dark-theme=true") != std::string::npos;
}

void theme_changed(bool dark) {
  const char* v = dark ? "dark" : "light";
  XChangeProperty(dpy, win, XInternAtom(dpy, "_GTK_THEME_VARIANT", False), A_UTF8, 8, PropModeReplace, (const unsigned char*)v, (int)strlen(v));
}

bool export_pdf(const std::string& path) {
  double pw = 210, ph = 297;
#ifdef __GLIBC__
  pw = (double)(int)(intptr_t)nl_langinfo(_NL_PAPER_WIDTH);
  ph = (double)(int)(intptr_t)nl_langinfo(_NL_PAPER_HEIGHT);
  if (pw < 50 || ph < 50) { pw = 210; ph = 297; }
#endif
  pw *= 72 / 25.4;
  ph *= 72 / 25.4;
  const double margin = 50, unit = 0.25;  // four layout pixels to a point
  CairoCanvas c;
  c.attach(cairo_pdf_surface_create(path.c_str(), pw, ph));
  app.paginate((int)((pw - 2 * margin) / unit), (int)((ph - 2 * margin) / unit), (float)(1 / unit * 72 / 96 * 0.8));
  for (int i = 0; i < app.page_count(); i++) {
    cairo_identity_matrix(c.cr);
    cairo_translate(c.cr, margin, margin);
    cairo_scale(c.cr, unit, unit);
    app.paint_page(c, i);
    c.unclip();
    cairo_show_page(c.cr);
  }
  cairo_surface_finish(c.surface);
  return cairo_surface_status(c.surface) == CAIRO_STATUS_SUCCESS;
}

// Printing goes through the desktop's own PDF viewer, which has the dialog for it.
void print() {
  std::string dir = env("XDG_RUNTIME_DIR");
  std::string t = (dir.empty() ? "/tmp" : dir) + "/light-md-viewer-XXXXXX";
  if (!mkdtemp(&t[0])) return message("Printing failed.", true);
  std::string pdf = t + "/" + base_name(app.path) + ".pdf";
  if (export_pdf(pdf)) spawn({"xdg-open", pdf}, nullptr);
  else message("Printing failed.", true);
}

bool register_types(bool on, std::string& msg) {
  std::string data = config_dir("XDG_DATA_HOME", "/.local/share"), apps = data + "/applications", icons = data + "/icons/hicolor/256x256/apps";
  std::string desktop = apps + "/light-md-viewer.desktop", icon = icons + "/light-md-viewer.png";
  bool ok;
  if (on) {
    std::string exe = full_path("/proc/self/exe"), quoted;
    for (char c : exe) { if (strchr("\"`$\\", c)) quoted += '\\'; if (c == '%') quoted += '%'; quoted += c; }
    ok = make_dirs(apps) && write_file(desktop,
        "[Desktop Entry]\nType=Application\nName=Light MD Viewer\nComment=Read-only Markdown viewer\nExec=\"" + quoted +
        "\" %f\nIcon=light-md-viewer\nTerminal=false\nCategories=Utility;Viewer;\nMimeType=text/markdown;text/x-markdown;\n");
    if (ok && make_dirs(icons)) {
      CairoCanvas c;
      c.attach(cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 256, 256));
      draw_icon(c.cr, 256);
      cairo_surface_write_to_png(c.surface, icon.c_str());
    }
  } else {
    ok = unlink(desktop.c_str()) == 0 || errno == ENOENT;
    unlink(icon.c_str());
  }
  spawn({"update-desktop-database", apps}, nullptr);
  msg = !ok ? "Could not change " + desktop
      : on  ? "Added to the applications that open Markdown.\n\nIf you move this program, add it again."
            : "Removed.";
  return ok;
}

}  // namespace host

// ---------------------------------------------------------------- events

static int mods(unsigned s) { return (s & ControlMask ? WITH_CTRL : 0) | (s & ShiftMask ? WITH_SHIFT : 0) | (s & Mod1Mask ? WITH_ALT : 0); }

static void on_key(XKeyEvent& e, XIC ic) {
  static const struct { KeySym sym; Key k; } map[] = {
    {XK_Up, KEY_UP}, {XK_Down, KEY_DOWN}, {XK_Left, KEY_LEFT}, {XK_Right, KEY_RIGHT}, {XK_Prior, KEY_PGUP}, {XK_Next, KEY_PGDN},
    {XK_Home, KEY_HOME}, {XK_End, KEY_END}, {XK_Return, KEY_ENTER}, {XK_KP_Enter, KEY_ENTER}, {XK_Escape, KEY_ESC},
    {XK_BackSpace, KEY_BACKSPACE}, {XK_Delete, KEY_DELETE}, {XK_F5, KEY_F5}, {XK_F10, KEY_MENU}, {XK_Menu, KEY_MENU}};
  char buf[64];
  KeySym sym = 0;
  Status st = 0;
  int n = ic ? Xutf8LookupString(ic, &e, buf, sizeof buf, &sym, &st) : XLookupString(&e, buf, sizeof buf, &sym, nullptr);
  if (st == XBufferOverflow) n = 0;
  int m = mods(e.state);
  for (auto& k : map) if (k.sym == sym) { app.key(k.k, 0, m); return; }
  if (m & WITH_CTRL) {
    KeySym plain = XLookupKeysym(&e, 0);
    if (sym == XK_KP_Add) plain = '=';
    if (sym == XK_KP_Subtract) plain = '-';
    if (sym == XK_KP_0) plain = '0';
    if (sym == '+' || sym == '=') plain = '=';
    if (plain >= ' ' && plain < 127) app.key(KEY_NONE, (char)plain, m);
    return;
  }
  if (n > 0 && !(m & WITH_ALT)) app.text(std::string(buf, n));
}

static void on_button(XButtonEvent& e) {
  static Time last = 0;
  static int clicks = 0, lx, ly;
  int m = mods(e.state);
  switch (e.button) {
    case 1: {
      bool again = e.time - last < 400 && abs(e.x - lx) < 5 && abs(e.y - ly) < 5;
      clicks = again ? clicks + 1 : 1;
      last = e.time;
      lx = e.x;
      ly = e.y;
      app.mouse_down(e.x, e.y, clicks, m);
      break;
    }
    case 4: app.wheel(e.x, e.y, 0, 1, m); break;
    case 5: app.wheel(e.x, e.y, 0, -1, m); break;
    case 6: app.wheel(e.x, e.y, -1, 0, m); break;
    case 7: app.wheel(e.x, e.y, 1, 0, m); break;
    case 8: app.navigate(-1); break;
    case 9: app.navigate(1); break;
  }
}

static void on_selection_request(XSelectionRequestEvent& r) {
  XSelectionEvent n = {};
  n.type = SelectionNotify;
  n.requestor = r.requestor;
  n.selection = r.selection;
  n.target = r.target;
  n.time = r.time;
  Atom prop = r.property ? r.property : r.target;
  if (r.target == A_TARGETS) {
    Atom list[] = {A_TARGETS, A_UTF8, XA_STRING};
    XChangeProperty(dpy, r.requestor, prop, XA_ATOM, 32, PropModeReplace, (unsigned char*)list, 3);
    n.property = prop;
  } else if ((r.target == A_UTF8 || r.target == XA_STRING) && clip.size() / 4 + 64 < (size_t)std::max(XMaxRequestSize(dpy), XExtendedMaxRequestSize(dpy))) {
    XChangeProperty(dpy, r.requestor, prop, r.target, 8, PropModeReplace, (const unsigned char*)clip.data(), (int)clip.size());
    n.property = prop;
  }
  XSendEvent(dpy, r.requestor, False, 0, (XEvent*)&n);
}

static void on_client(XClientMessageEvent& e) {
  static Window source;
  if ((Atom)e.data.l[0] == A_DELETE && e.message_type != A_POSITION) { running = false; return; }
  if (e.message_type == A_POSITION) {
    source = (Window)e.data.l[0];
    XEvent r = {};
    r.xclient.type = ClientMessage;
    r.xclient.window = source;
    r.xclient.message_type = A_STATUS;
    r.xclient.format = 32;
    r.xclient.data.l[0] = (long)win;
    r.xclient.data.l[1] = 1;
    r.xclient.data.l[4] = (long)A_COPY;
    XSendEvent(dpy, source, False, 0, &r);
  } else if (e.message_type == A_DROP) {
    source = (Window)e.data.l[0];
    XConvertSelection(dpy, XInternAtom(dpy, "XdndSelection", False), A_URI, A_URI, win, (Time)e.data.l[2]);
    XEvent s;
    std::string uri;
    for (double end = now_ms() + 1000; now_ms() < end; usleep(2000)) {
      XSync(dpy, False);
      if (XCheckTypedWindowEvent(dpy, win, SelectionNotify, &s)) { if (s.xselection.property) uri = host::take_property(A_URI); break; }
    }
    XEvent r = {};
    r.xclient.type = ClientMessage;
    r.xclient.window = source;
    r.xclient.message_type = A_FINISHED;
    r.xclient.format = 32;
    r.xclient.data.l[0] = (long)win;
    r.xclient.data.l[1] = 1;
    r.xclient.data.l[2] = (long)A_COPY;
    XSendEvent(dpy, source, False, 0, &r);
    uri = uri.substr(0, uri.find_first_of("\r\n"));
    if (uri.compare(0, 7, "file://") == 0) {
      size_t slash = uri.find('/', 7);
      if (slash != std::string::npos) app.open(percent_decode(uri.substr(slash)));
    }
  }
}

static void present() {
  if (!dirty) return;
  dirty = false;
  screen.size(W, H);
  app.paint(screen);
  cairo_surface_flush(screen.surface);
  cairo_xlib_surface_set_size(target, W, H);
  cairo_t* cr = cairo_create(target);
  cairo_set_source_surface(cr, screen.surface, 0, 0);
  cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
  cairo_paint(cr);
  cairo_destroy(cr);
  cairo_surface_flush(target);
  XFlush(dpy);
}

int main(int argc, char** argv) {
  double t0 = now_ms();
  setlocale(LC_ALL, "");
  if (!strcmp(setlocale(LC_CTYPE, nullptr), "C")) setlocale(LC_CTYPE, "C.UTF-8");  // or only ASCII has upper case
  signal(SIGCHLD, SIG_IGN);  // nothing here waits for the programs it starts
  signal(SIGPIPE, SIG_IGN);
  std::string file, pdf;
  for (int i = 1; i < argc; i++) {
    if (!strcmp(argv[i], "--smoke")) smoke = true;
    else if (!strcmp(argv[i], "--pdf") && i + 1 < argc) pdf = argv[++i];
    else if (file.empty()) file = argv[i];
  }
  dpy = XOpenDisplay(nullptr);
  if (!dpy) { fprintf(stderr, "light-md-viewer: cannot open the X display\n"); return 1; }

  // The default handler exits, and a program that closes its window while pasting from here is enough.
  XSetErrorHandler([](Display*, XErrorEvent*) { return 0; });

  std::string saved;
  host::read_file(host::settings_path(), saved);
  app.start(saved);

  float scale = 1;
  if (const char* res = XResourceManagerString(dpy)) {
    const char* p = strstr(res, "Xft.dpi:");
    if (p) scale = std::min(4.f, std::max(0.5f, (float)atof(p + 8) / 96));
  }
  int scr = DefaultScreen(dpy), sw = DisplayWidth(dpy, scr), sh = DisplayHeight(dpy, scr);
  const int* s = app.settings.win;
  W = s[2] ? s[2] : (int)(900 * scale);
  H = s[2] ? s[3] : (int)(800 * scale);
  W = std::min(W, sw);
  H = std::min(H, sh);
  XSetWindowAttributes at = {};
  at.background_pixel = theme_for(app.dark).bg;
  at.bit_gravity = NorthWestGravity;
  at.event_mask = ExposureMask | KeyPressMask | ButtonPressMask | ButtonReleaseMask | PointerMotionMask | LeaveWindowMask | StructureNotifyMask | FocusChangeMask;
  win = XCreateWindow(dpy, DefaultRootWindow(dpy), 0, 0, W, H, 0, CopyFromParent, InputOutput, CopyFromParent,
                      CWBackPixel | CWBitGravity | CWEventMask, &at);

  static const char* names[] = {"WM_DELETE_WINDOW", "CLIPBOARD", "UTF8_STRING", "TARGETS", "text/uri-list", "LMV_SELECTION", "XdndEnter",
                                "XdndPosition", "XdndStatus", "XdndDrop", "XdndFinished", "XdndActionCopy", "XdndAware", "_NET_WM_ICON",
                                "_NET_WM_STATE", "_NET_WM_STATE_MAXIMIZED_VERT", "_NET_WM_STATE_MAXIMIZED_HORZ"};
  Atom a[17];
  XInternAtoms(dpy, (char**)names, 17, False, a);
  A_DELETE = a[0]; A_CLIPBOARD = a[1]; A_UTF8 = a[2]; A_TARGETS = a[3]; A_URI = a[4]; A_SELECTION = a[5];
  A_ENTER = a[6]; A_POSITION = a[7]; A_STATUS = a[8]; A_DROP = a[9]; A_FINISHED = a[10]; A_COPY = a[11];
  XSetWMProtocols(dpy, win, &A_DELETE, 1);
  long version = 5;
  XChangeProperty(dpy, win, a[12], XA_ATOM, 32, PropModeReplace, (unsigned char*)&version, 1);
  if (app.settings.maximized) XChangeProperty(dpy, win, a[14], XA_ATOM, 32, PropModeReplace, (unsigned char*)&a[15], 2);
  XClassHint hint = {(char*)"light-md-viewer", (char*)"light-md-viewer"};
  XSetClassHint(dpy, win, &hint);
  XSizeHints size = {};
  size.flags = PMinSize;
  size.min_width = 420;
  size.min_height = 320;
  XSetWMNormalHints(dpy, win, &size);
  {
    CairoCanvas c;
    c.attach(cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 64, 64));
    draw_icon(c.cr, 64);
    cairo_surface_flush(c.surface);
    auto* px = (uint32_t*)cairo_image_surface_get_data(c.surface);
    std::vector<unsigned long> data = {64, 64};
    data.insert(data.end(), px, px + 64 * 64);
    XChangeProperty(dpy, win, a[13], XA_CARDINAL, 32, PropModeReplace, (unsigned char*)data.data(), (int)data.size());
  }
  host::set_title("Light MD Viewer");
  host::theme_changed(app.dark);

  app.resize(W, H, scale);
  if (!file.empty()) app.open(file);
  if (!pdf.empty()) return !app.path.empty() && host::export_pdf(pdf) ? 0 : 1;
  target = cairo_xlib_surface_create(dpy, win, DefaultVisual(dpy, scr), W, H);
  XMapWindow(dpy, win);

  XIM im = nullptr;
  XIC ic = nullptr;
  if (pipe2(stamps, O_CLOEXEC)) return 1;
  bool exposed = false, settled = false, left = false;
  while (running) {
    while (XPending(dpy)) {
      XEvent e;
      XNextEvent(dpy, &e);
      if (XFilterEvent(&e, 0)) continue;
      switch (e.type) {
        case Expose: exposed = dirty = true; break;
        case ConfigureNotify:
          if (e.xconfigure.width != W || e.xconfigure.height != H) {
            W = e.xconfigure.width;
            H = e.xconfigure.height;
            app.resize(W, H, scale);
            dirty = true;
          }
          break;
        case KeyPress: on_key(e.xkey, ic); break;
        case ButtonPress: on_button(e.xbutton); break;
        case ButtonRelease: if (e.xbutton.button == 1) app.mouse_up(e.xbutton.x, e.xbutton.y); break;
        case FocusOut: left = true; break;
        case FocusIn: if (left) host::check_soon(); break;
        case MotionNotify:
          while (XCheckTypedWindowEvent(dpy, win, MotionNotify, &e)) {}
          app.mouse_move(e.xmotion.x, e.xmotion.y);
          break;
        case LeaveNotify: app.mouse_leave(); break;
        case SelectionRequest: on_selection_request(e.xselectionrequest); break;
        case ClientMessage: on_client(e.xclient); break;
      }
    }
    if (!running) break;
    if (exposed) present();
    if (exposed && smoke) {
      XSync(dpy, False);
      printf("ready %.1f\n", now_ms() - t0);
      return 0;
    }
    if (exposed && !settled) {
      // Everything the first picture did not need.
      settled = true;
      if (XSetLocaleModifiers("") && (im = XOpenIM(dpy, nullptr, nullptr, nullptr))) {
        ic = XCreateIC(im, XNInputStyle, XIMPreeditNothing | XIMStatusNothing, XNClientWindow, win, XNFocusWindow, win, nullptr);
        if (ic) XSetICFocus(ic);
      }
      if (installed("gsettings")) spawn({"gsettings", "get", "org.gnome.desktop.interface", "color-scheme"}, &scheme.fd);
      continue;
    }

    double now = now_ms(), next = 1e18;
    for (int i = 1; i < TIMER_COUNT; i++) {
      if (due[i] && due[i] <= now) { due[i] = 0; app.timer((TimerId)i); }
      if (due[i]) next = std::min(next, due[i]);
    }
    if ((exposed && dirty) || XPending(dpy)) continue;

    pollfd fds[] = {{ConnectionNumber(dpy), POLLIN, 0}, {notify_fd, POLLIN, 0}, {dialog.fd, POLLIN, 0}, {scheme.fd, POLLIN, 0}, {stamps[0], POLLIN, 0}};
    poll(fds, 5, next > 1e17 ? -1 : std::max(0, (int)(next - now) + 1));
    if (fds[0].revents & (POLLERR | POLLHUP)) break;
    if (fds[1].revents) {
      alignas(inotify_event) char buf[8192];
      for (ssize_t n; (n = read(notify_fd, buf, sizeof buf)) > 0;)
        for (char* p = buf; p < buf + n; p += sizeof(inotify_event) + ((inotify_event*)p)->len) {
          auto* ev = (inotify_event*)p;
          if (!(ev->mask & IN_Q_OVERFLOW) && (ev->wd != notify_wd || ev->mask & IN_IGNORED)) continue;
          if (!ev->len || watched == ev->name) host::check_soon();
        }
    }
    if (fds[4].revents & POLLIN) {
      std::pair<std::string, uint64_t>* answer;
      if (read(stamps[0], &answer, sizeof answer) == sizeof answer) {
        app.stamped(answer->first, answer->second);
        delete answer;
      }
    }
    if (fds[2].revents && dialog.pump()) app.dialog_result(dialog_kind, dialog.text);
    if (fds[3].revents && scheme.pump() && !scheme.text.empty()) {
      desktop_dark = scheme.text.find("dark") != std::string::npos;
      app.system_theme_changed();
    }
  }

  app.settings.win[2] = W;
  app.settings.win[3] = H;
  std::string path = host::settings_path(), disk;
  if (!path.empty()) {
    host::read_file(path, disk);
    host::write_file(path, app.closing(disk));
  }
  return 0;
}
