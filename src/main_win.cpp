#include "win.h"

#include <commdlg.h>
#include <dwmapi.h>
#include <shellapi.h>
#include <shlobj.h>
#include <windowsx.h>
#include <winspool.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>

#include <thread>

#include "app.h"

static App app;
static WinCanvas screen;
static HWND win;
static HANDLE changes = INVALID_HANDLE_VALUE;
static bool dirty = true, smoke = false, shown = false;
constexpr UINT_PTR TIMER_ANIMATE = 100;
constexpr UINT WM_STAMP = WM_APP + 1;

static float dpi_scale() { return GetDpiForWindow(win) / 96.0f; }

static void error_box(const std::string& s, bool error) {
  MessageBoxW(win, wide(s).c_str(), L"Light MD Viewer", MB_OK | (error ? MB_ICONWARNING : MB_ICONINFORMATION));
}

// ---------------------------------------------------------------- host

namespace host {

void invalidate() { dirty = true; if (shown) InvalidateRect(win, nullptr, FALSE); }
void set_title(const std::string& s) { SetWindowTextW(win, wide(s).c_str()); }
void set_timer(TimerId id, int ms) { SetTimer(win, id, ms, nullptr); }
void quit() { PostMessageW(win, WM_CLOSE, 0, 0); }
void message(const std::string& s, bool error) { if (smoke) { fprintf(stderr, "%s\n", s.c_str()); exit(1); } error_box(s, error); }
void open_url(const std::string& url) { ShellExecuteW(win, L"open", wide(url).c_str(), nullptr, nullptr, SW_SHOWNORMAL); }

void set_cursor(PointerKind c) {
  static const LPCWSTR ids[] = {IDC_ARROW, IDC_IBEAM, IDC_HAND};
  SetCursor(LoadCursorW(nullptr, ids[c]));
}

std::string full_path(const std::string& p) {
  std::wstring w = wide(p), out(32768, 0);
  DWORD n = GetFullPathNameW(w.c_str(), (DWORD)out.size(), &out[0], nullptr);
  return n && n < out.size() ? narrow(out.c_str()) : p;
}

bool read_file(const std::string& path, std::string& out) {
  HANDLE f = CreateFileW(wide(path).c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                         OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
  if (f == INVALID_HANDLE_VALUE) return false;
  LARGE_INTEGER size;
  bool ok = GetFileType(f) == FILE_TYPE_DISK && GetFileSizeEx(f, &size) && size.QuadPart < (1 << 30);
  if (ok) {
    out.resize((size_t)size.QuadPart);
    DWORD got = 0;
    ok = out.empty() || ReadFile(f, &out[0], (DWORD)out.size(), &got, nullptr);
    out.resize(got);
  }
  CloseHandle(f);
  return ok;
}

bool write_file(const std::string& path, const std::string& data) {
  std::wstring target = wide(path), temp = target + L".tmp";
  HANDLE f = CreateFileW(temp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
  if (f == INVALID_HANDLE_VALUE) return false;
  DWORD put = 0;
  bool ok = WriteFile(f, data.data(), (DWORD)data.size(), &put, nullptr) && put == data.size();
  CloseHandle(f);
  return ok && MoveFileExW(temp.c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING);
}

std::string settings_path() {
  wchar_t dir[MAX_PATH] = L"";
  if (!GetEnvironmentVariableW(L"APPDATA", dir, MAX_PATH)) return "";
  std::wstring d = std::wstring(dir) + L"\\light-md-viewer";
  CreateDirectoryW(d.c_str(), nullptr);
  return narrow((d + L"\\settings.txt").c_str());
}

void set_clipboard(const std::string& s) {
  std::wstring w;
  for (wchar_t c : wide(s)) { if (c == L'\n') w += L'\r'; w += c; }
  if (!OpenClipboard(win)) return;
  EmptyClipboard();
  if (HGLOBAL g = GlobalAlloc(GMEM_MOVEABLE, (w.size() + 1) * 2)) {
    memcpy(GlobalLock(g), w.c_str(), (w.size() + 1) * 2);
    GlobalUnlock(g);
    if (!SetClipboardData(CF_UNICODETEXT, g)) GlobalFree(g);
  }
  CloseClipboard();
}

std::string get_clipboard() {
  std::string out;
  if (!OpenClipboard(win)) return out;
  if (HANDLE h = GetClipboardData(CF_UNICODETEXT))
    if (auto* s = (const wchar_t*)GlobalLock(h)) { out = narrow(s); GlobalUnlock(h); }
  CloseClipboard();
  return out;
}

bool watch(const std::string& path) {
  if (changes != INVALID_HANDLE_VALUE) FindCloseChangeNotification(changes);
  changes = FindFirstChangeNotificationW(wide(dir_name(path)).c_str(), FALSE,
                                         FILE_NOTIFY_CHANGE_LAST_WRITE | FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_SIZE);
  // WSL and some servers never report a change, and a link can point into another folder.
  std::wstring full = wide(path), root = full.substr(0, 3);
  DWORD a = GetFileAttributesW(full.c_str());
  return changes != INVALID_HANDLE_VALUE && root.compare(0, 2, L"\\\\") && GetDriveTypeW(root.c_str()) != DRIVE_REMOTE &&
         !(a & FILE_ATTRIBUTE_REPARSE_POINT);
}

uint64_t file_stamp(const std::string& path) {
  HANDLE f = CreateFileW(wide(path).c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                         OPEN_EXISTING, 0, nullptr);
  if (f == INVALID_HANDLE_VALUE) return 0;
  BY_HANDLE_FILE_INFORMATION a = {};
  bool ok = GetFileInformationByHandle(f, &a);
  CloseHandle(f);
  WIN32_FILE_ATTRIBUTE_DATA b;
  if (!ok) {
    if (!GetFileAttributesExW(wide(path).c_str(), GetFileExInfoStandard, &b)) return 0;
    a.ftLastWriteTime = b.ftLastWriteTime;
    a.nFileSizeLow = b.nFileSizeLow;
  }
  uint64_t h = 1;
  for (DWORD v : {a.ftLastWriteTime.dwLowDateTime, a.ftLastWriteTime.dwHighDateTime, a.ftCreationTime.dwLowDateTime,
                  a.ftCreationTime.dwHighDateTime, a.nFileSizeLow, a.nFileSizeHigh, a.nFileIndexLow}) h = (h ^ v) * 0x100000001B3;
  return h | 1;
}

void ask_stamp(const std::string& path, int id) {
  std::thread([path, id] {
    auto* answer = new std::pair<int, uint64_t>(id, file_stamp(path));
    while (!PostMessageW(win, WM_STAMP, 0, (LPARAM)answer)) {  // fails while the queue is full
      if (!IsWindow(win)) { delete answer; return; }
      Sleep(100);
    }
  }).detach();
}

bool system_dark() {
  DWORD v = 1, n = sizeof v;
  RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize", L"AppsUseLightTheme",
               RRF_RT_REG_DWORD, nullptr, &v, &n);
  return v == 0;
}

void theme_changed(bool dark) {
  BOOL on = dark;
  DwmSetWindowAttribute(win, 20 /* DWMWA_USE_IMMERSIVE_DARK_MODE */, &on, sizeof on);
}

void open_dialog(DialogKind kind, const std::string& suggested) {
  wchar_t file[4096] = L"";
  OPENFILENAMEW o = {sizeof o};
  o.hwndOwner = win;
  o.lpstrFile = file;
  o.nMaxFile = 4096;
  bool ok;
  if (kind == DLG_OPEN) {
    o.lpstrFilter = L"Markdown\0*.md;*.markdown;*.txt\0All files\0*.*\0";
    o.Flags = OFN_FILEMUSTEXIST | OFN_NOCHANGEDIR | OFN_HIDEREADONLY;
    ok = GetOpenFileNameW(&o);
  } else {
    std::wstring s = wide(suggested);
    if (s.size() < 4095) lstrcpyW(file, s.c_str());
    o.lpstrFilter = L"PDF\0*.pdf\0";
    o.lpstrDefExt = L"pdf";
    o.Flags = OFN_OVERWRITEPROMPT | OFN_NOCHANGEDIR | OFN_HIDEREADONLY;
    ok = GetSaveFileNameW(&o);
  }
  if (ok) app.dialog_result(kind, narrow(file));
}

static bool print_pages(HDC dc, const wchar_t* output) {
  int dx = GetDeviceCaps(dc, LOGPIXELSX), pw = GetDeviceCaps(dc, PHYSICALWIDTH), ph = GetDeviceCaps(dc, PHYSICALHEIGHT);
  int ox = GetDeviceCaps(dc, PHYSICALOFFSETX), oy = GetDeviceCaps(dc, PHYSICALOFFSETY), margin = dx * 7 / 10;
  int w = pw - 2 * margin, h = ph - 2 * margin;
  if (w < 100 || h < 100) return false;
  app.paginate(w, h, dx / 96.0f * 0.8f);
  std::wstring title = wide(base_name(app.path));
  DOCINFOW di = {sizeof di, title.c_str(), output};
  if (StartDocW(dc, &di) <= 0) return false;
  WinCanvas c;
  bool ok = true;
  for (int i = 0; ok && i < app.page_count(); i++) {
    ok = StartPage(dc) > 0;
    SetViewportOrgEx(dc, margin - ox, margin - oy, nullptr);
    c.printer(dc, w, h);
    app.paint_page(c, i);
    c.unclip();
    ok = ok && EndPage(dc) > 0;
  }
  return ok ? EndDoc(dc) > 0 : (AbortDoc(dc), false);
}

static bool print_to(HDC dc, const wchar_t* output) {
  app.printing = true;
  bool ok = print_pages(dc, output);
  app.printing = false;
  return ok;
}

void print() {
  if (app.printing) return;
  PRINTDLGW pd = {sizeof pd};
  pd.hwndOwner = win;
  pd.Flags = PD_RETURNDC | PD_NOPAGENUMS | PD_NOSELECTION | PD_USEDEVMODECOPIESANDCOLLATE;
  if (!PrintDlgW(&pd)) return;
  if (!print_to(pd.hDC, nullptr)) message("Printing failed.", true);
  DeleteDC(pd.hDC);
  GlobalFree(pd.hDevMode);
  GlobalFree(pd.hDevNames);
}

bool export_pdf(const std::string& path) {
  if (app.printing) return false;
  HDC dc = CreateDCW(L"WINSPOOL", L"Microsoft Print to PDF", nullptr, nullptr);
  if (!dc) return false;
  bool ok = print_to(dc, wide(path).c_str());
  DeleteDC(dc);
  return ok;
}

// Adds the viewer to "Open with" for this user. Windows lets only the user choose the default app,
// so this does not try to.
bool register_types(bool on, std::string& msg) {
  const std::wstring classes = L"Software\\Classes\\", id = L"LightMDViewer.md";
  LSTATUS err = 0;
  auto set = [&](const std::wstring& key, const wchar_t* name, const std::wstring& v) {
    if (!err) err = RegSetKeyValueW(HKEY_CURRENT_USER, key.c_str(), name, REG_SZ, v.c_str(), (DWORD)(v.size() + 1) * 2);
  };
  if (on) {
    wchar_t exe[4096];
    GetModuleFileNameW(nullptr, exe, 4096);
    set(classes + id, nullptr, L"Markdown Document");
    set(classes + id, L"FriendlyTypeName", L"Markdown Document");
    set(classes + id + L"\\DefaultIcon", nullptr, std::wstring(exe) + L",0");
    set(classes + id + L"\\shell\\open\\command", nullptr, L"\"" + std::wstring(exe) + L"\" \"%1\"");
  } else {
    LSTATUS e = RegDeleteTreeW(HKEY_CURRENT_USER, (classes + id).c_str());
    if (e != ERROR_FILE_NOT_FOUND) err = e;
  }
  for (const wchar_t* ext : {L".md", L".markdown"}) {
    std::wstring key = classes + ext + L"\\OpenWithProgids";
    if (on) { if (!err) err = RegSetKeyValueW(HKEY_CURRENT_USER, key.c_str(), id.c_str(), REG_NONE, nullptr, 0); }
    else {
      LSTATUS e = RegDeleteKeyValueW(HKEY_CURRENT_USER, key.c_str(), id.c_str());
      if (e != ERROR_FILE_NOT_FOUND && !err) err = e;
    }
  }
  SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
  msg = err ? "The registry could not be changed (error " + std::to_string(err) + ")."
      : on  ? "Added.\n\nTo make it the default: right-click a .md file, Open with, Choose another app, Light MD Viewer, Always.\n\nIf you move this program, add it again."
            : "Removed.";
  return !err;
}

}  // namespace host

// ---------------------------------------------------------------- window

static void render() {
  if (!dirty) return;
  dirty = false;
  RECT r;
  GetClientRect(win, &r);
  if (r.right <= 0 || r.bottom <= 0) return;
  screen.size(r.right, r.bottom);
  app.paint(screen);
  GdiFlush();
}

static int mods() {
  return (GetKeyState(VK_CONTROL) < 0 ? WITH_CTRL : 0) | (GetKeyState(VK_SHIFT) < 0 ? WITH_SHIFT : 0) | (GetKeyState(VK_MENU) < 0 ? WITH_ALT : 0);
}

static bool key_down(WPARAM vk) {
  static const struct { int vk; Key k; } map[] = {
    {VK_UP, KEY_UP}, {VK_DOWN, KEY_DOWN}, {VK_LEFT, KEY_LEFT}, {VK_RIGHT, KEY_RIGHT}, {VK_PRIOR, KEY_PGUP}, {VK_NEXT, KEY_PGDN},
    {VK_HOME, KEY_HOME}, {VK_END, KEY_END}, {VK_RETURN, KEY_ENTER}, {VK_ESCAPE, KEY_ESC}, {VK_BACK, KEY_BACKSPACE},
    {VK_DELETE, KEY_DELETE}, {VK_F5, KEY_F5}, {VK_F10, KEY_MENU}, {VK_APPS, KEY_MENU}};
  int m = mods();
  for (auto& e : map) if ((int)vk == e.vk) { app.key(e.k, 0, m); return true; }
  if ((m & WITH_CTRL) && !(m & WITH_ALT)) {
    char ch = vk == VK_OEM_PLUS || vk == VK_ADD ? '=' : vk == VK_OEM_MINUS || vk == VK_SUBTRACT ? '-' : vk == VK_NUMPAD0 ? '0'
            : (vk >= 'A' && vk <= 'Z') || (vk >= '0' && vk <= '9') ? (char)vk : 0;
    if (ch) { app.key(KEY_NONE, ch, m); return true; }
  }
  return false;
}

static void save() {
  WINDOWPLACEMENT wp = {sizeof wp};
  if (GetWindowPlacement(win, &wp)) {
    RECT r = wp.rcNormalPosition;
    // Measured from the work area, while creating a window takes screen coordinates.
    MONITORINFO m = {sizeof m};
    if (GetMonitorInfoW(MonitorFromWindow(win, MONITOR_DEFAULTTONEAREST), &m)) OffsetRect(&r, m.rcWork.left - m.rcMonitor.left, m.rcWork.top - m.rcMonitor.top);
    int v[] = {(int)r.left, (int)r.top, (int)(r.right - r.left), (int)(r.bottom - r.top)};
    std::copy(v, v + 4, app.settings.win);
    app.settings.maximized = wp.showCmd == SW_SHOWMAXIMIZED || (wp.showCmd == SW_SHOWMINIMIZED && (wp.flags & WPF_RESTORETOMAXIMIZED));
  }
  std::string file = host::settings_path(), now;
  if (file.empty()) return;
  host::read_file(file, now);
  host::write_file(file, app.closing(now));
}

static double since_start() {
  FILETIME made, x, now;
  GetProcessTimes(GetCurrentProcess(), &made, &x, &x, &x);
  GetSystemTimePreciseAsFileTime(&now);
  auto t = [](FILETIME f) { return (double)((uint64_t)f.dwHighDateTime << 32 | f.dwLowDateTime); };
  return (t(now) - t(made)) / 10000;
}

static bool checking = false;  // TIMER_FILE is due shortly

static LRESULT CALLBACK proc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
  static int clicks = 0;
  static DWORD last = 0;
  static POINT at;
  static wchar_t high = 0;
  static bool left = false;
  switch (msg) {
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: {
      render();
      PAINTSTRUCT ps;
      HDC dc = BeginPaint(h, &ps);
      BitBlt(dc, 0, 0, screen.w, screen.h, screen.dc, 0, 0, SRCCOPY);
      EndPaint(h, &ps);
      if (smoke) {
        GdiFlush();
        printf("ready %.1f\n", since_start());
        fflush(stdout);
        PostQuitMessage(0);
      }
      return 0;
    }
    case WM_SIZE:
      if (wp != SIZE_MINIMIZED && LOWORD(lp)) { app.resize(LOWORD(lp), HIWORD(lp), dpi_scale()); dirty = true; }
      return 0;
    case WM_DPICHANGED: {
      RECT* r = (RECT*)lp;
      SetWindowPos(h, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE);
      RECT c;
      GetClientRect(h, &c);
      app.resize(c.right, c.bottom, HIWORD(wp) / 96.0f);
      return 0;
    }
    case WM_GETMINMAXINFO: ((MINMAXINFO*)lp)->ptMinTrackSize = {420, 320}; return 0;
    case WM_MOUSEMOVE: {
      TRACKMOUSEEVENT t = {sizeof t, TME_LEAVE, h, 0};
      TrackMouseEvent(&t);
      app.mouse_move(GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
      return 0;
    }
    case WM_MOUSELEAVE: app.mouse_leave(); return 0;
    case WM_LBUTTONDOWN: {
      POINT p = {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
      DWORD now = (DWORD)GetMessageTime();
      bool again = now - last < GetDoubleClickTime() && abs(p.x - at.x) < 5 && abs(p.y - at.y) < 5;
      clicks = again ? clicks + 1 : 1;
      last = now;
      at = p;
      SetCapture(h);
      app.mouse_down(p.x, p.y, clicks, mods());
      return 0;
    }
    case WM_LBUTTONUP: ReleaseCapture(); app.mouse_up(GET_X_LPARAM(lp), GET_Y_LPARAM(lp)); return 0;
    case WM_XBUTTONUP: app.navigate(GET_XBUTTON_WPARAM(wp) == XBUTTON1 ? -1 : 1); return TRUE;
    case WM_MOUSEWHEEL:
    case WM_MOUSEHWHEEL: {
      POINT p = {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
      ScreenToClient(h, &p);
      float d = GET_WHEEL_DELTA_WPARAM(wp) / 120.0f;
      app.wheel(p.x, p.y, msg == WM_MOUSEHWHEEL ? d : 0, msg == WM_MOUSEWHEEL ? d : 0, mods());
      return 0;
    }
    case WM_SETCURSOR: if (LOWORD(lp) == HTCLIENT) return TRUE; break;
    case WM_KEYDOWN: if (key_down(wp)) return 0; break;
    case WM_SYSKEYDOWN: if ((wp == VK_LEFT || wp == VK_RIGHT || wp == VK_F10) && key_down(wp)) return 0; break;
    case WM_CHAR: {
      wchar_t s[3] = {(wchar_t)wp};
      if (IS_HIGH_SURROGATE(s[0])) { high = s[0]; return 0; }
      if (IS_LOW_SURROGATE(s[0])) { s[1] = s[0]; s[0] = high; }
      if (s[0] >= 32 && s[0] != 127) app.text(narrow(s));
      return 0;
    }
    case WM_STAMP: {
      auto* answer = (std::pair<int, uint64_t>*)lp;
      app.stamped(answer->first, answer->second);
      delete answer;
      return 0;
    }
    case WM_ACTIVATE:
      if (LOWORD(wp) == WA_INACTIVE) left = true;
      else if (left) SetTimer(h, TIMER_FILE, 1, nullptr);
      break;
    case WM_TIMER:
      KillTimer(h, wp);
      if (wp == TIMER_FILE) checking = false;
      if (wp == TIMER_ANIMATE) { BOOL off = FALSE; DwmSetWindowAttribute(h, DWMWA_TRANSITIONS_FORCEDISABLED, &off, sizeof off); }
      else app.timer((TimerId)wp);
      return 0;
    case WM_DROPFILES: {
      wchar_t f[4096];
      UINT n = DragQueryFileW((HDROP)wp, 0, f, 4096);
      DragFinish((HDROP)wp);
      if (n) { SetForegroundWindow(h); app.open(narrow(f)); }
      return 0;
    }
    case WM_SETTINGCHANGE: if (lp && !lstrcmpW((LPCWSTR)lp, L"ImmersiveColorSet")) app.system_theme_changed(); return 0;
    case WM_ENDSESSION: if (wp) save(); return 0;
    case WM_CLOSE: save(); DestroyWindow(h); return 0;
    case WM_DESTROY: PostQuitMessage(0); return 0;
  }
  return DefWindowProcW(h, msg, wp, lp);
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, LPWSTR, int show) {
  // Keep a planted DLL beside a downloaded .exe from being picked up.
  SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32);
  std::string file, pdf;
  for (int i = 1; i < __argc; i++) {
    if (!lstrcmpW(__wargv[i], L"--smoke")) smoke = true;
    else if (!lstrcmpW(__wargv[i], L"--register") || !lstrcmpW(__wargv[i], L"--unregister")) {
      std::string msg;
      return host::register_types(__wargv[i][2] == L'r', msg) ? 0 : 1;
    }
    else if (!lstrcmpW(__wargv[i], L"--pdf") && i + 1 < __argc) pdf = narrow(__wargv[++i]);
    else if (file.empty()) file = narrow(__wargv[i]);
  }

  std::string saved;
  host::read_file(host::settings_path(), saved);
  app.start(saved);

  WNDCLASSEXW wc = {sizeof wc};
  wc.lpfnWndProc = proc;
  wc.hInstance = inst;
  wc.lpszClassName = L"LightMDViewer";
  wc.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(1));
  wc.hIconSm = (HICON)LoadImageW(inst, MAKEINTRESOURCEW(1), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), 0);
  RegisterClassExW(&wc);

  const int* s = app.settings.win;
  RECT want = {s[0], s[1], s[0] + s[2], s[1] + s[3]};
  bool placed = s[2] && MonitorFromRect(&want, MONITOR_DEFAULTTONULL);
  win = CreateWindowExW(WS_EX_ACCEPTFILES, wc.lpszClassName, L"Light MD Viewer", WS_OVERLAPPEDWINDOW, placed ? s[0] : CW_USEDEFAULT,
                        placed ? s[1] : 0, placed ? s[2] : CW_USEDEFAULT, placed ? s[3] : 0, nullptr, nullptr, inst, nullptr);
  if (!win) return 1;
  if (!placed) {
    int k = GetDpiForWindow(win);
    RECT at;
    MONITORINFO m = {sizeof m};
    GetWindowRect(win, &at);
    GetMonitorInfoW(MonitorFromWindow(win, MONITOR_DEFAULTTONEAREST), &m);
    int w = std::min<int>(900 * k / 96, m.rcWork.right - m.rcWork.left), h = std::min<int>(800 * k / 96, m.rcWork.bottom - m.rcWork.top);
    SetWindowPos(win, nullptr, std::min<int>(at.left, m.rcWork.right - w), std::min<int>(at.top, m.rcWork.bottom - h), w, h, SWP_NOZORDER | SWP_NOACTIVATE);
  }
  host::theme_changed(app.dark);
  // The opening animation lasts longer than starting the program does.
  BOOL off = TRUE;
  DwmSetWindowAttribute(win, DWMWA_TRANSITIONS_FORCEDISABLED, &off, sizeof off);
  SetTimer(win, TIMER_ANIMATE, 500, nullptr);

  if (app.settings.maximized && show == SW_SHOWNORMAL) show = SW_SHOWMAXIMIZED;
  RECT c;
  GetClientRect(win, &c);
  app.resize(c.right, c.bottom, dpi_scale());
  if (!file.empty()) app.open(file);
  if (!pdf.empty()) return !app.path.empty() && host::export_pdf(host::full_path(pdf)) ? 0 : 1;
  if (show != SW_SHOWMAXIMIZED) render();
  shown = true;
  ShowWindow(win, smoke ? SW_SHOWNOACTIVATE : show);
  UpdateWindow(win);

  MSG m;
  for (;;) {
    while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) {
      if (m.message == WM_QUIT) return (int)m.wParam;
      TranslateMessage(&m);
      DispatchMessageW(&m);
    }
    bool watching = changes != INVALID_HANDLE_VALUE;
    if (MsgWaitForMultipleObjects(watching, &changes, FALSE, INFINITE, QS_ALLINPUT) == WAIT_OBJECT_0 && watching) {
      // Something in the folder changed. Look again shortly, once an editor has finished saving.
      if (!FindNextChangeNotification(changes)) { FindCloseChangeNotification(changes); changes = INVALID_HANDLE_VALUE; }
      if (!checking) SetTimer(win, TIMER_FILE, 60, nullptr);
      checking = true;
    }
  }
}
