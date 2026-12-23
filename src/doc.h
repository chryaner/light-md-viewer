#pragma once
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

// A parsed document: a flat tree of blocks over one UTF-8 string. Find, selection and anchors all
// work in byte offsets into `text`.

enum RunFlag : uint16_t {
  RF_BOLD = 1,
  RF_ITALIC = 2,
  RF_CODE = 4,
  RF_STRIKE = 8,
  RF_IMAGE = 16,  // covers one U+FFFC in the text
};

enum Tok : uint8_t { T_NONE, T_KEYWORD, T_TITLE, T_CONST, T_STRING, T_BUILTIN, T_COMMENT, T_TAG, T_ADD, T_DEL };

struct Run {
  uint32_t off, len;
  uint16_t flags;
  Tok tok;
  int link, img;
};

enum Kind : uint8_t {
  K_DOC, K_QUOTE, K_LIST, K_ITEM, K_TABLE, K_ROW,          // containers
  K_PARA, K_HEAD, K_CELL, K_CODE, K_FRONT, K_RULE,         // leaves
};

enum Align : uint8_t { A_LEFT, A_CENTER, A_RIGHT };

struct Node {
  Kind kind;
  uint8_t level = 0;   // heading level
  Align align = A_LEFT;
  int8_t task = -1;    // -1 none, 0 open, 1 done
  bool ordered = false, tight = false, header = false;
  int num = 0;         // first number of an ordered list, column count of a table, column of a cell
  uint32_t off = 0, len = 0;
  uint32_t run0 = 0, run1 = 0;
  int child = -1, last = -1, next = -1;
};

struct ImageRef {
  std::string src, alt;
  int w = 0, h = 0;    // from HTML attributes, in CSS pixels; negative is a percentage
};

struct Heading {
  int level;
  uint32_t off;
  std::string text;
};

struct Tab { uint32_t off, len; };  // `len` spaces in the text that stand for one tab

struct Doc {
  std::string text;
  std::vector<Tab> tabs;
  std::vector<Node> nodes;
  std::vector<Run> runs;
  std::vector<std::string> links;
  std::vector<ImageRef> images;
  std::vector<Heading> headings;
  std::unordered_map<std::string, uint32_t> anchors;
  uint32_t front_len = 0;

  std::string source(uint32_t from, uint32_t to) const;  // text with its tabs put back
};

Doc parse(const std::string& markdown);
void highlight(const std::string& lang, const char* s, uint32_t n, std::vector<Run>& out, uint32_t base);
std::string slugify(const std::string& heading);
