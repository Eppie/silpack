#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace silpack::samba {

// The names of all characters, as in the file UnicodeData that comes with Samba.
class CharacterNames {
 public:
  explicit CharacterNames(std::string_view unicodeData);

  /// Empty if there is no such character.
  std::string nameOf(std::uint16_t character) const;

 private:
  std::vector<std::string_view> names_;
};

inline constexpr std::uint16_t kFirstIdeograph = 0x4E00;
inline constexpr std::uint16_t kFirstSyllable = 0xAC00;
inline constexpr std::uint16_t kFirstPrivate = 0xE000;
inline constexpr std::uint16_t kFirstCompatible = 0xF900;

}  // namespace silpack::samba
