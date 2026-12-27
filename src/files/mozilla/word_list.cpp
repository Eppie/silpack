#include "files/mozilla/word_list.h"

#include <algorithm>
#include <cstddef>
#include <string_view>
#include <unordered_set>

namespace silpack::mozilla {
namespace {

bool isWordLetter(char c) {
  return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
}

}  // namespace

Bytes listWords(ByteView text) {
  constexpr std::size_t kShortestString = 3, kLongestString = 80;
  constexpr std::size_t kShortestWord = 4;
  const std::string_view all(reinterpret_cast<const char*>(text.data()), text.size());
  Bytes list;
  std::unordered_set<std::string_view> known;
  const auto add = [&](std::string_view word) {
    if (!known.insert(word).second) return;
    list.insert(list.end(), word.begin(), word.end());
    list.push_back(0);
  };

  for (std::size_t i = 0; i < all.size(); ++i) {
    const char quote = all[i];
    if (quote != '"' && quote != '\'') continue;
    const std::string_view next = all.substr(i + 1, kLongestString + 1);
    const std::size_t length = next.find_first_of(quote == '"' ? "\"\n" : "'\n");
    if (length == std::string_view::npos || next[length] != quote || length < kShortestString) continue;
    add(next.substr(0, length));
    i += length + 1;
  }
  known.clear();
  for (std::size_t start = 0; start < all.size();) {
    const auto begin = all.begin() + static_cast<std::ptrdiff_t>(start);
    const auto length = static_cast<std::size_t>(std::find_if_not(begin, all.end(), isWordLetter) - begin);
    if (length >= kShortestWord) add(all.substr(start, length));
    start += length + 1;
  }
  return list;
}

}  // namespace silpack::mozilla
