#pragma once

#include <set>
#include <string>
#include <string_view>

namespace silpack::webster {

// All words so far in alphabetical order. As the headwords are in that order too, the next one
// is often a word that was mentioned before and comes soon after the last headword.
class WordList {
 public:
  void add(const std::string& word) { words_.insert(word); }

  /// The first word after `last` that starts with `start`, or an empty one if there is none.
  std::string_view findAfter(std::string_view last, std::string_view start) const {
    const auto found = last < start ? words_.lower_bound(start) : words_.upper_bound(last);
    return found != words_.end() && std::string_view(*found).starts_with(start) ? std::string_view(*found)
                                                                                : std::string_view{};
  }

 private:
  std::set<std::string, std::less<>> words_;
};

}  // namespace silpack::webster
