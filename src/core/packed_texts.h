#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <type_traits>

namespace silpack {

// Store the characters and their offsets instead of one pointer and length per text.
// Views have static lifetime and preserve embedded zeros. They are not C strings.
template <const auto& kTexts>
class PackedTexts {
 public:
  static constexpr std::size_t size() { return kTexts.size(); }

  constexpr std::string_view operator[](std::size_t i) const {
    return {data_.letters.data() + data_.entries[i].start, data_.entries[i].length};
  }

 private:
  static constexpr std::size_t kLetters = [] {
    std::size_t letters = 0;
    for (const std::string_view text : kTexts) letters += text.size();
    return letters;
  }();
  static_assert(kLetters <= 0xFFFF);
  using Offset = std::conditional_t<(kLetters <= 0xFF), std::uint8_t, std::uint16_t>;

  struct Entry {
    Offset start;
    Offset length;
  };

  struct Data {
    std::array<Entry, kTexts.size()> entries{};
    std::array<char, kLetters ? kLetters : 1> letters{};
  };

  static constexpr Data data_ = [] {
    Data data;
    std::size_t end = 0;
    for (std::size_t i = 0; i < kTexts.size(); ++i) {
      data.entries[i] = {static_cast<Offset>(end), static_cast<Offset>(kTexts[i].size())};
      for (const char c : kTexts[i]) data.letters[end++] = c;
    }
    return data;
  }();
};

}  // namespace silpack
