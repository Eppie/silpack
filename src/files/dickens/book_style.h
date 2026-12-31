#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string_view>

#include "core/bytes.h"

namespace silpack::dickens {
namespace book {
using Byte = std::uint8_t;
inline bool letter(Byte c) { return (c | 32) >= 'a' && (c | 32) <= 'z'; }
inline bool besideDash(Byte c) { return c > 32 && c != '-'; }
inline bool sentence(Byte c) { return c == '.' || c == '?' || c == '!'; }
inline bool mark(ByteView v, std::size_t i) {
  return !i || i + 1 == v.size() || !letter(v[i - 1]) || !letter(v[i + 1]);
}

// Use a few bits to tell the decoder which punctuation swaps to undo.
// Do not touch apostrophes inside words.
inline unsigned style(ByteView v) {
  unsigned single = 0, dbl = 0, tick = 0, tight = 0, wide = 0, two = 0, one = 0;
  for (std::size_t i = 0; i < v.size(); i++) {
    const auto c = v[i];
    if (mark(v, i)) {
      single += c == '\'';
      dbl += c == '"';
      tick += c == '`';
    }
    if (i + 1 < v.size()) tight += c == '-' && v[i + 1] == '-';
    if (i + 2 >= v.size()) continue;
    wide += c == ' ' && v[i + 1] == '-' && v[i + 2] == ' ';
    if (sentence(c) && v[i + 1] == ' ') {
      one += letter(v[i + 2]);
      two += i + 3 < v.size() && v[i + 2] == ' ' && letter(v[i + 3]);
    }
  }
  return static_cast<unsigned>((single > dbl && single + dbl + tick > 30) | ((tick > dbl && tick > 30) << 1) |
                               ((tight > wide && tight > 10) << 2) | ((two > one) << 3));
}

inline void exchange(Bytes& result, ByteView v, unsigned flags, bool undo) {
  const auto swapQuote = [](Byte& c, Byte other) {
    if (c == other)
      c = '"';
    else if (c == '"')
      c = other;
  };
  for (std::size_t i = 0; i < v.size(); i++) {
    Byte c = v[i];
    if ((flags & 3) && mark(v, i)) {
      if (undo && (flags & 2)) swapQuote(c, '`');
      if (flags & 1) swapQuote(c, '\'');
      if (!undo && (flags & 2)) swapQuote(c, '`');
    }
    if ((flags & 4) && i && besideDash(v[i - 1]) && i + 2 < v.size()) {
      if (c == '-' && v[i + 1] == '-' && besideDash(v[i + 2])) {
        result.insert(result.end(), {' ', '-', ' '});
        i++;
        continue;
      }
      if (c == ' ' && v[i + 1] == '-' && v[i + 2] == ' ' && i + 3 < v.size() && besideDash(v[i + 3])) {
        result.insert(result.end(), {'-', '-'});
        i += 2;
        continue;
      }
    }
    if ((flags & 8) && i && sentence(v[i - 1]) && c == ' ' && i + 1 < v.size()) {
      if (letter(v[i + 1]))
        result.push_back(' ');
      else if (v[i + 1] == ' ' && i + 2 < v.size() && letter(v[i + 2]))
        i++;
    }
    result.push_back(c);
  }
}

// These markers survive punctuation exchange. Leave the repeated headers alone.
template <class Style>
Bytes transform(ByteView text, bool undo, Style choose) {
  Bytes result;
  std::size_t last = 0;
  bool inside = false;
  const auto finish = [&](std::size_t end) {
    auto v = text.subspan(last, end - last);
    if (inside)
      exchange(result, v, choose(v), undo);
    else
      result.insert(result.end(), v.begin(), v.end());
    last = end;
    inside = !inside;
  };
  for (std::size_t pos = 0; pos < text.size();) {
    std::size_t end = pos;
    while (end < text.size() && text[end] != '\n') end++;
    std::string_view line(reinterpret_cast<const char*>(text.data() + pos), end - pos);
    if (end < text.size()) end++;
    if (!inside && line.starts_with("*END*"))
      finish(end);
    else if (inside) {
      while (line.starts_with('*')) line.remove_prefix(1);
      if (line.starts_with("The Project Gutenberg") || line.starts_with("Project Gutenberg")) finish(pos);
    }
    pos = end;
  }
  if (last < text.size()) finish(text.size());
  return result;
}
}  // namespace book
}  // namespace silpack::dickens
