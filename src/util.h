#pragma once
#include <cstdint>
#include <string>
#include <vector>

inline uint32_t utf8_next(const char*& p, const char* end) {
  unsigned char c = (unsigned char)*p++;
  if (c < 0x80) return c;
  int n = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0;
  if (!n) return 0xFFFD;
  uint32_t cp = c & (0x3F >> n);
  while (n--) {
    if (p >= end || ((unsigned char)*p & 0xC0) != 0x80) return 0xFFFD;
    cp = cp << 6 | (*p++ & 0x3F);
  }
  return cp;
}

inline void utf8_put(std::string& s, uint32_t c) {
  if (c == 0 || c > 0x10FFFF || (c >= 0xD800 && c < 0xE000)) c = 0xFFFD;
  if (c < 0x80) s += (char)c;
  else if (c < 0x800) { s += (char)(0xC0 | c >> 6); s += (char)(0x80 | (c & 63)); }
  else if (c < 0x10000) { s += (char)(0xE0 | c >> 12); s += (char)(0x80 | (c >> 6 & 63)); s += (char)(0x80 | (c & 63)); }
  else { s += (char)(0xF0 | c >> 18); s += (char)(0x80 | (c >> 12 & 63)); s += (char)(0x80 | (c >> 6 & 63)); s += (char)(0x80 | (c & 63)); }
}

inline bool utf8_cont(char c) { return ((unsigned char)c & 0xC0) == 0x80; }
inline char lower(char c) { return c >= 'A' && c <= 'Z' ? (char)(c + 32) : c; }
inline bool is_alpha(char c) { return (lower(c) >= 'a' && lower(c) <= 'z'); }
inline bool is_digit(char c) { return c >= '0' && c <= '9'; }
inline bool is_space(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; }
inline bool is_slash(char c) { return c == '/' || c == '\\'; }
inline std::string lower(std::string s) { for (char& c : s) c = lower(c); return s; }

uint32_t fold_char(uint32_t cp);
std::string fold(const std::string& s);
std::string limit_marks(const char* s, size_t n, int& marks);
std::string to_utf8(const std::string& bytes);
std::string percent_decode(const std::string& s);
std::string dir_name(const std::string& path);
std::string base_name(const std::string& path);
bool is_markdown(const std::string& path);
bool is_viewable(const std::string& path);
bool is_web_url(const std::string& url);
std::string resolve_local(const std::string& dir, const std::string& ref);

struct Match { uint32_t off, len; };
std::vector<Match> find_all(const std::string& folded, const std::string& query, uint32_t from);
