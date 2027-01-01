#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

#include "core/array.h"
#include "core/bytes.h"
#include "core/fail.h"
#include "core/map.h"
#include "core/symbols/symbol_coder.h"
#include "files/webster/markup_codes.h"

namespace silpack::webster {

// Common words and the following space each take one of the unused control codes.
// An assignment is made only for a byte that never occurs in the input to this step.
// The assignments are stored in the archive and available to all sections.
class CommonWords {
 public:
  std::string_view spelling(std::uint8_t byte) const {
    if (byte < words_.size()) return words_[byte];
    return {};
  }

  void code(SymbolCoder& coder) {
    for (auto& word : words_) {
      const auto n = coder.codeEvenly(word.empty() ? 0 : static_cast<std::uint32_t>(word.size() - 1), 4);
      if (n == 0) continue;
      word.resize(n + 1);
      for (std::size_t i = 0; i < n; ++i) {
        word[i] = static_cast<char>(coder.codeEvenly(static_cast<std::uint8_t>(word[i]), 7));
        if (!letter(static_cast<std::uint8_t>(word[i]))) fail<std::invalid_argument>("invalid common word");
      }
      word[n] = ' ';
    }
  }

  Bytes shorten(ByteView text) {
    std::array<bool, 32> used{};
    for (auto b : text)
      if (b < used.size()) used[b] = true;
    HashMap<std::string_view, std::size_t> counts;
    visit(text, [&](auto word) {
      if (counts.size() < (1u << 20) || counts.contains(word)) ++counts[word];
    });
    Array<std::pair<std::string_view, std::size_t>> ranked;
    ranked.reserve(counts.size());
    counts.forEach([&](const auto& item) { ranked.push_back(item); });
    const auto byFrequency = [](const auto& a, const auto& b) {
      return a.second == b.second ? a.first < b.first : a.second > b.second;
    };
    std::partial_sort(ranked.begin(),
                      ranked.begin() + static_cast<std::ptrdiff_t>(std::min(ranked.size(), words_.size())),
                      ranked.end(), byFrequency);
    std::size_t rank = 0;
    HashMap<std::string_view, std::uint8_t> codes;
    for (std::uint8_t c = 1; c < words_.size(); ++c) {
      if (used[c] || c == 2 || c == 10 || c == 26) continue;
      if (rank == ranked.size() || ranked[rank].second < 4) break;
      const auto w = ranked[rank++].first;
      codes.emplace(w, c);
      words_[c] = w;
    }

    Bytes out;
    out.reserve(text.size());
    const auto* start = text.data();
    visit(text, [&](std::string_view word) {
      const auto found = codes.find(word);
      if (found == codes.end()) return;
      const auto* at = reinterpret_cast<const std::uint8_t*>(word.data());
      out.insert(out.end(), start, at);
      out.push_back(found->second);
      start = at + word.size();
    });
    if (!text.empty()) out.insert(out.end(), start, text.data() + text.size());
    return out;
  }

  Bytes restore(ByteView text, std::size_t size) const {
    Bytes out;
    out.reserve(text.size());
    for (auto b : text) {
      const auto word = spelling(b);
      if (word.empty())
        out.push_back(b);
      else
        out.insert(out.end(), word.begin(), word.end());
      if ((out.size() + 1) / 2 > size) fail("invalid Webster expansion");
    }
    return out;
  }

 private:
  static bool letter(std::uint8_t c) { return (c | 32) >= 'a' && (c | 32) <= 'z'; }

  // Leave the headword stream unchanged, including any incomplete heading at the end.
  template <class Use>
  static void visit(ByteView text, const Use& use) {
    bool inside = false;
    std::size_t i = 0;
    while (i < text.size()) {
      const auto byte = text[i];
      if (byte == openingTag(Element::kHeadword)) inside = true;
      if (byte == closingTag(Element::kHeadword)) inside = false;
      if (inside || !letter(byte)) {
        ++i;
        continue;
      }
      const auto start = i++;
      while (i < text.size() && letter(text[i])) ++i;
      if (i < text.size() && text[i] == ' ' && i - start <= 15)
        use(std::string_view(reinterpret_cast<const char*>(text.data() + start), i - start + 1));
    }
  }

  std::array<std::string, 32> words_;
};

}  // namespace silpack::webster
