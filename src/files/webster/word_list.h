#pragma once

#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace silpack::webster {

// All words so far in alphabetical order. As the headwords are in that order too, the next one
// is often a word that was mentioned before and comes soon after the last headword.
class WordList {
 public:
  void add(const std::string& word) {
    auto [stored, fresh] = words_.insert(word);
    if (fresh) additions_.push_back(&*stored);
  }

  // Words newly seen in a parallel section of the dictionary. Pointers into a
  // set remain valid while its owner imports words from another section.
  void import(const WordList& other) {
    for (const auto* word : other.additions_) words_.insert(*word);
  }
  void clearAdditions() { additions_.clear(); }

  /// The first word after `last` that starts with `start`, or an empty one if there is none.
  std::string_view findAfter(std::string_view last, std::string_view start) const {
    const auto found = last < start ? words_.lower_bound(start) : words_.upper_bound(last);
    return found != words_.end() && std::string_view(*found).starts_with(start) ? std::string_view(*found)
                                                                                : std::string_view{};
  }

 private:
  std::set<std::string, std::less<>> words_;
  std::vector<const std::string*> additions_;
};

}  // namespace silpack::webster
