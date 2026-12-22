#include <cstring>

#include "doc.h"
#include "util.h"

// One lexer for every language: comments, strings, numbers, keywords, and names before '('. It
// colours a block for reading and does not try to be a grammar.

namespace {

struct Lang {
  const char* names;
  const char *line1, *line2, *open, *close;
  const char* quotes;
  const char* keywords;
  enum { NONE = 0, NOCASE = 1, KEYS = 2, SHELL = 4, TRIPLE = 8, CPP = 16 };
  int opts;
};

#define C_COMMON "break case char const continue default do double else enum extern float for goto if int long register return short signed sizeof static struct switch typedef union unsigned void volatile while bool inline "

const Lang LANGS[] = {
  {" c h cpp c++ cc cxx hpp hxx arduino objectivec ", "//", 0, "/*", "*/", "\"'",
   C_COMMON "alignas auto catch class concept consteval constexpr co_await co_return co_yield decltype delete explicit export final friend mutable namespace new noexcept operator override private protected public requires static_assert static_cast template this throw try typename using virtual", Lang::CPP},
  {" js javascript jsx mjs cjs ts typescript tsx ", "//", 0, "/*", "*/", "\"'`",
   "abstract any as async await boolean break case catch class const continue debugger declare default delete do else enum export extends finally for from function get if implements import in instanceof interface keyof let namespace never new number of private protected public readonly return satisfies set static string super switch this throw try type typeof unknown var void while with yield", 0},
  {" cs csharp c# ", "//", 0, "/*", "*/", "\"'",
   C_COMMON "abstract as async await base byte catch checked class decimal delegate event explicit finally fixed foreach get implicit in interface internal is lock namespace new object operator out override params partial private protected public readonly record ref sbyte sealed set string this throw try typeof uint ulong unchecked unsafe ushort using var virtual where yield", 0},
  {" java kotlin kt scala groovy dart ", "//", 0, "/*", "*/", "\"'",
   C_COMMON "abstract as assert boolean by byte catch class companion data def extends final finally fun implements import in instanceof interface internal is lateinit native new object open override package private protected public sealed strictfp super suspend synchronized this throw throws trait transient try typealias val var when with yield", 0},
  {" go golang ", "//", 0, "/*", "*/", "\"'`",
   "any bool break byte case chan const continue default defer else error fallthrough float32 float64 for func go goto if import int int8 int16 int32 int64 interface map package range return rune select string struct switch type uint uint8 uint16 uint32 uint64 var", 0},
  {" rs rust ", "//", 0, "/*", "*/", "\"",
   "as async await bool box break char const continue crate dyn else enum extern f32 f64 fn for i8 i16 i32 i64 i128 if impl in isize let loop match mod move mut pub ref return self Self static str String struct super trait type u8 u16 u32 u64 u128 union unsafe use usize where while", 0},
  {" swift ", "//", 0, "/*", "*/", "\"",
   "actor as async await break case catch class continue default defer deinit do else enum extension fallthrough false for func guard if import in init inout internal is let open operator private protocol public repeat rethrows return self static struct subscript super switch throw throws try typealias var where while", 0},
  {" php ", "//", "#", "/*", "*/", "\"'",
   "abstract and array as break case catch class clone const continue declare default do echo else elseif enum extends final finally fn for foreach function global if implements include instanceof interface match namespace new or print private protected public readonly require require_once return static switch throw trait try use var while xor yield", 0},
  {" py python py3 ", "#", 0, 0, 0, "\"'",
   "and as assert async await break case class continue def del elif else except finally for from global if import in is lambda match nonlocal not or pass raise return try while with yield", Lang::TRIPLE},
  {" rb ruby ", "#", 0, "=begin", "=end", "\"'",
   "alias and begin break case class def defined do else elsif end ensure extend for if in include module next not or raise redo require rescue retry return self super then undef unless until when while yield", 0},
  {" sh bash shell zsh console shellsession ", "#", 0, 0, 0, "\"'",
   "case do done elif else esac export fi for function if in local readonly return select set shift source then trap unset until while", Lang::SHELL},
  {" ps1 powershell pwsh ps ", "#", 0, "<#", "#>", "\"'",
   "begin break catch class continue data do dynamicparam else elseif end enum exit filter finally for foreach function if in param process return switch throw trap try until using while", Lang::NOCASE | Lang::SHELL},
  {" bat cmd batch dos ", "rem ", "::", 0, 0, "\"",
   "call cd cls copy defined del do echo else endlocal exist exit for goto if in md mkdir move not pause popd pushd rd ren set setlocal shift start", Lang::NOCASE},
  {" lua ", "--", 0, "--[[", "]]", "\"'",
   "and break do else elseif end for function goto if in local not or repeat return then until while", 0},
  {" sql mysql postgres postgresql sqlite plsql ", "--", 0, "/*", "*/", "'",
   "add all alter and as asc begin between by cascade case check column commit constraint create cross database default delete desc distinct drop else end exists foreign from full group having if in index inner insert int integer into is join key left like limit not null offset on or order outer primary references returning right rollback select serial set table text then timestamp trigger union unique update using values varchar view when where with", Lang::NOCASE},
  {" json json5 jsonc ", "//", 0, "/*", "*/", "\"", "", Lang::KEYS},
  {" yaml yml ", "#", 0, 0, 0, "\"'", "", Lang::KEYS},
  {" toml ini cfg conf properties env dotenv editorconfig ", "#", ";", 0, 0, "\"'", "", Lang::KEYS},
  {" css scss less sass ", 0, 0, "/*", "*/", "\"'", "", Lang::KEYS},
  {" dockerfile docker ", "#", 0, 0, 0, "\"'",
   "add arg as cmd copy entrypoint env expose from healthcheck label onbuild run shell stopsignal user volume workdir", Lang::NOCASE},
  {" makefile make cmake nginx r perl pl elixir ex nim julia jl ", "#", 0, 0, 0, "\"'",
   "break case def default do else elsif end endif endfunction endforeach for foreach function if ifdef ifeq ifndef in include library local my next package return set sub then unless use while", 0},
};

bool word_in(const char* list, const char* s, size_t n, bool nocase) {
  for (const char* p = list; *p;) {
    while (*p == ' ') p++;
    const char* e = p;
    while (*e && *e != ' ') e++;
    if ((size_t)(e - p) == n && n) {
      size_t i = 0;
      while (i < n && (nocase ? lower(p[i]) == lower(s[i]) : p[i] == s[i])) i++;
      if (i == n) return true;
    }
    p = e;
  }
  return false;
}

struct Out {
  std::vector<Run>& runs;
  uint32_t base;
  const char* s;
  size_t first = runs.size();
  void add(const char* a, const char* b, Tok t) {
    if (a >= b) return;
    uint32_t off = base + (uint32_t)(a - s), len = (uint32_t)(b - a);
    if (runs.size() > first && runs.back().tok == t) runs.back().len += len;
    else runs.push_back({off, len, RF_CODE, t, -1, -1});
  }
};

bool starts(const char* p, const char* end, const char* w) {
  size_t n = w ? strlen(w) : 0;
  if (!n || (size_t)(end - p) < n) return false;
  for (size_t i = 0; i < n; i++) if (lower(p[i]) != w[i]) return false;
  return true;
}

void lex_diff(const char* s, const char* end, Out& o) {
  while (s < end) {
    const char* e = (const char*)memchr(s, '\n', end - s);
    e = e ? e + 1 : end;
    bool head = starts(s, end, "+++") || starts(s, end, "---") || starts(s, end, "@@") || starts(s, end, "diff ");
    o.add(s, e, head ? T_CONST : *s == '+' ? T_ADD : *s == '-' ? T_DEL : T_NONE);
    s = e;
  }
}

void lex_markup(const char* s, const char* end, Out& o) {
  while (s < end) {
    if (starts(s, end, "<!--")) {
      const char* e = s + 4;
      while (e < end && !starts(e, end, "-->")) e++;
      e = e < end ? e + 3 : end;
      o.add(s, e, T_COMMENT);
      s = e;
    } else if (*s == '<' && s + 1 < end && (is_alpha(s[1]) || s[1] == '/' || s[1] == '!' || s[1] == '?')) {
      const char* e = s + 1;
      while (e < end && (is_alpha(*e) || is_digit(*e) || strchr("/!?-:", *e))) e++;
      o.add(s, e, T_TAG);
      s = e;
      while (s < end && *s != '>') {
        e = s + 1;
        if (*s == '"' || *s == '\'') {
          while (e < end && *e != *s) e++;
          if (e < end) e++;
          o.add(s, e, T_STRING);
        } else if (is_alpha(*s)) {
          while (e < end && !is_space(*e) && *e != '=' && *e != '>') e++;
          o.add(s, e, T_CONST);
        } else {
          o.add(s, e, T_NONE);
        }
        s = e;
      }
      if (s < end) { o.add(s, s + 1, T_TAG); s++; }
    } else {
      o.add(s, s + 1, T_NONE);
      s++;
    }
  }
}

void lex(const Lang& L, const char* s, const char* end, Out& o) {
  const char* begin = s;
  auto word = [](char c) { return is_alpha(c) || is_digit(c) || c == '_' || (c & 0x80); };
  while (s < end) {
    bool line_start = s == begin || s[-1] == '\n';
    const char* e = s + 1;
    if (starts(s, end, L.open)) {
      e = s + strlen(L.open);
      while (e < end && !starts(e, end, L.close)) e++;
      e = e < end ? e + strlen(L.close) : end;
      o.add(s, e, T_COMMENT);
    } else if ((starts(s, end, L.line1) || starts(s, end, L.line2)) &&
               (line_start || is_space(s[-1]) || *s == '/' || *s == '-')) {
      while (e < end && *e != '\n') e++;
      o.add(s, e, T_COMMENT);
    } else if ((L.opts & Lang::CPP) && *s == '#') {
      while (e < end && (is_alpha(*e) || *e == ' ')) e++;
      o.add(s, e, T_KEYWORD);
    } else if (*s && strchr(L.quotes, *s)) {
      bool triple = (L.opts & Lang::TRIPLE) && end - s > 5 && s[1] == *s && s[2] == *s;
      if (triple) {
        e = s + 3;
        while (e < end && !(e + 2 < end && *e == *s && e[1] == *s && e[2] == *s)) e++;
        e = e < end ? e + 3 : end;
      } else {
        while (e < end && *e != *s && (*e != '\n' || *s == '`')) e += *e == '\\' && e + 1 < end ? 2 : 1;
        if (e < end && *e == *s) e++;
      }
      const char* after = e;
      while (after < end && *after == ' ') after++;
      bool key = (L.opts & Lang::KEYS) && after < end && *after == ':';
      o.add(s, e, key ? T_CONST : T_STRING);
    } else if (is_digit(*s)) {
      while (e < end && (word(*e) || (*e == '.' && e + 1 < end && is_digit(e[1])))) e++;
      o.add(s, e, T_CONST);
    } else if ((L.opts & Lang::SHELL) && *s == '$') {
      while (e < end && (word(*e) || *e == '{' || *e == '}' || *e == ':')) e++;
      o.add(s, e, T_CONST);
    } else if (word(*s)) {
      while (e < end && (word(*e) || ((L.opts & (Lang::KEYS | Lang::SHELL)) && (*e == '-' || *e == '.')))) e++;
      size_t n = e - s;
      const char* after = e;
      while (after < end && *after == ' ') after++;
      char next = after < end ? *after : 0;
      Tok t = T_NONE;
      if (word_in(L.keywords, s, n, L.opts & Lang::NOCASE)) t = T_KEYWORD;
      else if (word_in("true false null nil None True False undefined nullptr NULL yes no on off", s, n, false)) t = T_CONST;
      else if (L.opts & Lang::KEYS) t = next == ':' || next == '=' ? T_CONST : T_NONE;
      else if (L.opts & Lang::SHELL) t = word_in("cd echo git npm npx node sudo apt apt-get cat ls cp mv rm mkdir curl wget docker make cmake python pip cargo go grep sed awk chmod tar", s, n, false) ? T_BUILTIN : T_NONE;
      else if (next == '(') t = T_TITLE;
      o.add(s, e, t);
    } else {
      o.add(s, e, T_NONE);
    }
    s = e;
  }
}

}  // namespace

void highlight(const std::string& lang, const char* s, uint32_t n, std::vector<Run>& out, uint32_t base) {
  Out o{out, base, s};
  if (lang == "diff" || lang == "patch") return lex_diff(s, s + n, o);
  if (word_in("html xml svg xhtml vue svelte xaml plist", lang.data(), lang.size(), false)) return lex_markup(s, s + n, o);
  for (const Lang& L : LANGS)
    if (word_in(L.names, lang.data(), lang.size(), false)) return lex(L, s, s + n, o);
  o.add(s, s + n, T_NONE);
}
