#include "files/samba/character_names.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cstddef>

#include "core/packed_texts.h"

namespace silpack::samba {
namespace {

constexpr std::uint16_t kLastIdeograph = 0x9FA5;
constexpr std::uint16_t kLastSyllable = 0xD7A3;

/// Koreans write each syllable as one character, made up of two or three letters.
std::string nameOfSyllable(std::size_t index) {
  static constexpr std::array<std::string_view, 19> kFirstViews = {
      "KIYEOK",  "SSANGKIYEOK", "NIEUN",   "TIKEUT",    "SSANGTIKEUT", "RIEUL", "MIEUM",
      "PIEUP",   "SSANGPIEUP",  "SIOS",    "SSANGSIOS", "IEUNG",       "CIEUC", "SSANGCIEUC",
      "CHIEUCH", "KHIEUKH",     "THIEUTH", "PHIEUPH",   "HIEUH"};
  static constexpr PackedTexts<kFirstViews> kFirst;
  static constexpr std::array<std::string_view, 21> kMiddleViews = {
      "A",  "AE", "YA", "YAE", "EO", "E",  "YEO", "YE", "O",  "WA", "WAE",
      "OE", "YO", "U",  "WEO", "WE", "WI", "YU",  "EU", "YI", "I"};
  static constexpr PackedTexts<kMiddleViews> kMiddle;
  static constexpr std::array<std::string_view, 28> kLastViews = {
      "",           "KIYEOK",       "SSANGKIYEOK",  "KIYEOKSIOS",  "NIEUN",      "NIEUNCIEUC",
      "NIEUNHIEUH", "TIKEUT",       "RIEUL",        "RIEULKIYEOK", "RIEULMIEUM", "RIEULPIEUP",
      "RIEULSIOS",  "RIEULTHIEUTH", "RIEULPHIEUPH", "RIEULHIEUH",  "MIEUM",      "PIEUP",
      "PIEUPSIOS",  "SIOS",         "SSANGSIOS",    "IEUNG",       "CIEUC",      "CHIEUCH",
      "KHIEUKH",    "THIEUTH",      "PHIEUPH",      "HIEUH"};
  static constexpr PackedTexts<kLastViews> kLast;
  const std::size_t last = index % kLast.size();
  const std::size_t middle = index / kLast.size() % kMiddle.size();
  const std::size_t first = index / kLast.size() / kMiddle.size();
  std::string name = "HANGUL SYLLABLE ";
  name.append(kFirst[first]).append(" ").append(kMiddle[middle]);
  if (last > 0) name.append(" ").append(kLast[last]);
  return name;
}

}  // namespace

CharacterNames::CharacterNames(std::string_view unicodeData) : names_(std::size_t{1} << 16) {
  while (!unicodeData.empty()) {
    const std::size_t end = std::min(unicodeData.find('\n'), unicodeData.size());
    std::string_view line = unicodeData.substr(0, end);
    unicodeData.remove_prefix(std::min(end + 1, unicodeData.size()));

    std::array<std::string_view, 11> fields;
    for (std::string_view& field : fields) {
      const std::size_t length = std::min(line.find(';'), line.size());
      field = line.substr(0, length);
      line.remove_prefix(std::min(length + 1, line.size()));
    }
    std::uint16_t character = 0;
    const auto [rest, error] = std::from_chars(fields[0].data(), fields[0].data() + fields[0].size(), character, 16);
    if (error != std::errc{} || fields[0].size() != 4) continue;
    // The tenth field has the name in older versions of Unicode.
    names_[character] = fields[1] == "<control>" ? fields[10] : fields[1].substr(0, fields[1].find('-') == 27 ? 27 : fields[1].size());
  }
}

std::string CharacterNames::nameOf(std::uint16_t character) const {
  if (character >= kFirstIdeograph && character <= kLastIdeograph) return "CJK UNIFIED IDEOGRAPH";
  if (character >= kFirstSyllable && character <= kLastSyllable) return nameOfSyllable(character - kFirstSyllable);
  if (character >= kFirstPrivate && character < kFirstCompatible) return "USER DEFINED CHAR";
  return std::string(names_[character]);
}

}  // namespace silpack::samba
