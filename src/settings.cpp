#include <cstdio>
#include <cstdlib>

#include "app.h"

// One "key value" pair per line. A line that makes no sense is skipped, so a damaged file costs
// only the settings it damaged.

static int bounded(const char* s, int lo, int hi, int fallback) {
  char* end;
  long v = strtol(s, &end, 10);
  return end == s || v < lo || v > hi ? fallback : (int)v;
}

void Settings::load(const std::string& data) {
  for (size_t at = 0; at < data.size();) {
    size_t nl = data.find('\n', at);
    if (nl == std::string::npos) nl = data.size();
    std::string line = data.substr(at, nl - at);
    at = nl + 1;
    if (!line.empty() && line.back() == '\r') line.pop_back();
    size_t sp = line.find(' ');
    if (sp == std::string::npos) continue;
    std::string key = line.substr(0, sp), value = line.substr(sp + 1);
    const char* v = value.c_str();
    if (key == "theme") theme = bounded(v, 0, 2, 0);
    else if (key == "width") width = bounded(v, 0, 3, 1);
    else if (key == "zoom") zoom = bounded(v, -6, 10, 0);
    else if (key == "outline") outline = value == "1";
    else if (key == "maximized") maximized = value == "1";
    else if (key == "window") {
      int r[4];
      if (sscanf(v, "%d %d %d %d", r, r + 1, r + 2, r + 3) == 4 && r[2] >= 200 && r[3] >= 150 && r[2] < 20000 && r[3] < 20000)
        for (int i = 0; i < 4; i++) win[i] = r[i];
    } else if (key == "recent" && recent.size() < 10) recent.push_back(value);
    else if (key == "place" && places.size() < 50) {
      size_t p = value.find(' ');
      if (p != std::string::npos) places.push_back({value.substr(p + 1), bounded(v, 0, 0x7FFFFFFF, 0)});
    }
  }
}

std::string Settings::save() const {
  std::string s;
  auto put = [&](const char* k, const std::string& v) { s += k; s += ' '; s += v; s += '\n'; };
  put("theme", std::to_string(theme));
  put("width", std::to_string(width));
  put("zoom", std::to_string(zoom));
  put("outline", outline ? "1" : "0");
  put("maximized", maximized ? "1" : "0");
  if (win[2]) put("window", std::to_string(win[0]) + " " + std::to_string(win[1]) + " " + std::to_string(win[2]) + " " + std::to_string(win[3]));
  for (auto& r : recent) if (r.find('\n') == std::string::npos) put("recent", r);
  for (auto& p : places) if (p.first.find('\n') == std::string::npos) put("place", std::to_string(p.second) + " " + p.first);
  return s;
}

static bool same_path(const std::string& a, const std::string& b) {
#ifdef _WIN32
  return fold(a) == fold(b);
#else
  return a == b;
#endif
}

void Settings::drop_recent(const std::string& path) {
  for (size_t i = 0; i < recent.size(); i++) if (same_path(recent[i], path)) recent.erase(recent.begin() + i--);
}

void Settings::add_recent(const std::string& path) {
  drop_recent(path);
  recent.insert(recent.begin(), path);
  if (recent.size() > 10) recent.resize(10);
}

void Settings::add_place(const std::string& path, int offset) {
  for (size_t i = 0; i < places.size(); i++) if (same_path(places[i].first, path)) places.erase(places.begin() + i--);
  if (offset > 0) places.insert(places.begin(), {path, offset});
  if (places.size() > 50) places.resize(50);
}

int Settings::place(const std::string& path) const {
  for (auto& p : places) if (same_path(p.first, path)) return p.second;
  return 0;
}
