#include "util.h"

#ifdef _WIN32
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <cwctype>
#include <filesystem>
#endif

uint32_t fold_char(uint32_t c) {
  if (c < 0x80) return c >= 'A' && c <= 'Z' ? c + 32 : c;
  if ((c >= 0xC0 && c <= 0xDE && c != 0xD7) || (c >= 0x391 && c <= 0x3A9) || (c >= 0x410 && c <= 0x42F)) return c + 32;
  if (c >= 0x400 && c <= 0x40F) return c + 80;
  if (c > 0xFFFF || (c >= 0x2E80 && c < 0xA640)) return c;
#ifdef _WIN32
  // towlower() knows only ASCII unless the program changes its locale.
  return (uint32_t)(uintptr_t)CharLowerW((LPWSTR)(uintptr_t)c);
#else
  return (uint32_t)std::towlower((wint_t)c);
#endif
}

// Folding must not move anything, because match offsets index the original text. A character whose
// lower case has another byte length ('İ') is left alone, so only it stays case-sensitive.
std::string fold(const std::string& s) {
  std::string out;
  out.reserve(s.size());
  const char *p = s.data(), *end = p + s.size();
  while (p < end) {
    if ((unsigned char)*p < 0x80) { out += lower(*p++); continue; }
    const char* start = p;
    uint32_t c = utf8_next(p, end);
    size_t before = out.size();
    utf8_put(out, fold_char(c));
    if (out.size() - before != (size_t)(p - start)) {
      out.resize(before);
      out.append(start, p);
    }
  }
  return out;
}

std::vector<Match> find_all(const std::string& folded, const std::string& query, uint32_t from) {
  std::vector<Match> hits;
  std::string q = fold(query);
  if (q.empty()) return hits;
  for (size_t at = folded.find(q, from); at != std::string::npos; at = folded.find(q, at + q.size()))
    hits.push_back({(uint32_t)at, (uint32_t)q.size()});
  return hits;
}

static int hex(char c) {
  return is_digit(c) ? c - '0' : lower(c) >= 'a' && lower(c) <= 'f' ? lower(c) - 'a' + 10 : -1;
}

std::string percent_decode(const std::string& s) {
  std::string out;
  for (size_t i = 0; i < s.size(); i++) {
    if (s[i] == '%' && i + 2 < s.size() && hex(s[i + 1]) >= 0 && hex(s[i + 2]) >= 0) {
      out += (char)(hex(s[i + 1]) * 16 + hex(s[i + 2]));
      i += 2;
    } else {
      out += s[i];
    }
  }
  return out;
}

static size_t last_slash(const std::string& p) {
#ifdef _WIN32
  return p.find_last_of("/\\");
#else
  return p.find_last_of('/');
#endif
}

std::string dir_name(const std::string& p) {
  size_t i = last_slash(p);
  return i == std::string::npos ? "." : i == 0 ? p.substr(0, 1) : p.substr(0, i);
}

std::string base_name(const std::string& p) {
  size_t i = last_slash(p);
  return i == std::string::npos ? p : p.substr(i + 1);
}

static bool ends_with(const std::string& path, const char* ext) {
  std::string p = lower(path), e = ext;
  return p.size() > e.size() && p.compare(p.size() - e.size(), e.size(), e) == 0;
}

bool is_markdown(const std::string& p) { return ends_with(p, ".md") || ends_with(p, ".markdown"); }
bool is_viewable(const std::string& p) { return is_markdown(p) || ends_with(p, ".txt"); }

bool is_web_url(const std::string& url) {
  std::string u = lower(url.substr(0, 8));
  if (u.compare(0, 7, "http://") != 0 && u != "https://") return false;
  for (char c : url) if ((unsigned char)c <= ' ' || c == '"') return false;
  return true;
}

// Turns a link or image reference into a path on this machine, or "" when it must not be opened.
//
// '//host/x.png' and '\\host\x.png' are UNC paths on Windows. Opening one makes Windows log in to
// that host over SMB, so a document could collect the reader's NTLM hash just by being opened. The
// test runs after percent-decoding, or '%5C%5Chost' would walk around it.
std::string resolve_local(const std::string& dir, const std::string& ref) {
  std::string r = percent_decode(ref.substr(0, ref.find_first_of("?#")));
  if (r.find('\0') != std::string::npos) return "";
  if (lower(r.substr(0, 8)) == "file:///") {
#ifdef _WIN32
    r = r.substr(8);
#else
    r = r.substr(7);
#endif
  }
  if (r.empty() || (r.size() > 1 && is_slash(r[0]) && is_slash(r[1]))) return "";
#ifdef _WIN32
  if (r.size() > 2 && is_alpha(r[0]) && r[1] == ':' && is_slash(r[2])) return r;
  if (r.find(':') != std::string::npos) return "";
  if (is_slash(r[0])) return dir.size() > 1 && dir[1] == ':' ? dir.substr(0, 2) + r : "";
  return dir + "\\" + r;
#else
  size_t colon = r.find(':');
  if (colon != std::string::npos && r.find('/') > colon) return "";
  std::filesystem::path full = std::filesystem::path(r[0] == '/' ? r : dir + "/" + r).lexically_normal();
  // The automounter connects to whatever host is named under /net.
  if (full.string().compare(0, 5, "/net/") == 0 && dir.compare(0, 5, "/net/")) return "";
  return full.string();
#endif
}

static bool is_mark(uint32_t c) {
  return (c >= 0x300 && c < 0x370) || (c >= 0x1AB0 && c < 0x1B00) || (c >= 0x1DC0 && c < 0x1E00) || (c >= 0x200B && c < 0x2010) ||
         (c >= 0x20D0 && c < 0x2100) || (c >= 0xFE00 && c < 0xFE30);
}

// Thousands of accents on one letter take the system's text drawing seconds. Nobody writes 64.
std::string limit_marks(const char* s, size_t n, int& marks) {
  std::string out;
  for (const char *p = s, *end = s + n; p < end;) {
    const char* q = p;
    marks = is_mark(utf8_next(q, end)) ? marks + 1 : 0;
    if (marks <= 64) out.append(p, q);
    p = q;
  }
  return out;
}

// Everything after this can assume valid UTF-8. Bytes that are not become the Latin-1 characters
// they most likely were, and UTF-16, which PowerShell writes, is converted.
std::string to_utf8(const std::string& s) {
  std::string out;
  size_t n = s.size();
  auto at = [&](size_t i) { return (uint32_t)(unsigned char)s[i]; };
  if (n >= 2 && ((at(0) == 0xFF && at(1) == 0xFE) || (at(0) == 0xFE && at(1) == 0xFF))) {
    int lo = at(0) == 0xFF ? 0 : 1;
    for (size_t i = 2; i + 1 < n; i += 2) {
      uint32_t c = at(i + lo) | at(i + 1 - lo) << 8;
      if (c >= 0xD800 && c < 0xDC00 && i + 3 < n) {
        c = 0x10000 + ((c - 0xD800) << 10) + ((at(i + 2 + lo) | at(i + 3 - lo) << 8) - 0xDC00);
        i += 2;
      }
      utf8_put(out, c);
    }
    return out;
  }
  out.reserve(n);
  const char *p = s.data(), *end = p + n;
  if (n >= 3 && !s.compare(0, 3, "\xEF\xBB\xBF")) p += 3;
  while (p < end) {
    const char* q = p;
    while (q < end && !(*q & 0x80)) q++;
    out.append(p, q);
    if (q == end) break;
    p = q;
    uint32_t c = utf8_next(q, end);
    std::string back;
    utf8_put(back, c);
    if (back.size() == (size_t)(q - p) && !back.compare(0, back.size(), p, q - p)) { out += back; p = q; }
    else utf8_put(out, (unsigned char)*p++);
  }
  return out;
}
