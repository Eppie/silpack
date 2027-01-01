#include "files/reymont/roman_font.h"

#include <array>
#include <cstdint>
#include <cstdlib>
#include <string_view>

namespace silpack::reymont::roman_font {
namespace {

constexpr Length kSize = 717619;  // 10.95 points

/// `measure` is in units of 1/2^20 of the font size, as in the font's metric file.
constexpr Length scaled(Length measure) { return measure * kSize >> 20; }

struct Letters {
  Length width;
  std::string_view characters;
};
constexpr std::array kWidths = {
    Letters{291272, "!',.:;il"},
    Letters{320400, "fj"},
    Letters{349526, "-"},
    Letters{352442, "\252"},  // l with stroke
    Letters{378653, "I"},
    Letters{407781, "()t"},
    Letters{410694, "r"},
    Letters{413606, "s\261"},
    Letters{466035, "cez\242\246\271\273"},
    Letters{495163, "?"},
    Letters{524290, "\"0123456789ago{\241\363\377"},
    Letters{538853, "J"},
    Letters{553418, "kvy"},
    Letters{582544, "\014\015Sbdhnpu\221\253"},
    Letters{640798, "Z\231\233"},
    Letters{655362, "L\212"},
    Letters{684491, "F"},
    Letters{713616, "EP"},
    Letters{742744, "B"},
    Letters{757307, "CTw\202"},
    Letters{771870, "R"},
    Letters{786434, "AHNU"},
    Letters{800998, "D"},
    Letters{815562, "KO\323"},
    Letters{822843, "G"},
    Letters{873816, "m"},
    Letters{961197, "M"},
    Letters{1048579, "|"},
    Letters{1077707, "W"},
};

constexpr auto kWidthOf = [] {
  std::array<std::int32_t, 256> widths{};
  for (const Letters& letters : kWidths) {
    const auto width = static_cast<std::int32_t>(scaled(letters.width));
    for (const char c : letters.characters) widths[static_cast<std::uint8_t>(c)] = width;
  }
  return widths;
}();

constexpr WordSpace kWordSpace = {scaled(349526), scaled(174763), scaled(116509)};

}  // namespace

Length width(std::uint8_t character) { return kWidthOf[character]; }

Length kern(int steps) {
  constexpr std::array<Length, 5> kKerns = {0, 29128, 58254, 87382, 116509};
  constexpr Length kStep = 29127;
  const auto count = static_cast<std::size_t>(std::abs(steps));
  const Length measure = count < kKerns.size() ? kKerns[count] : static_cast<Length>(count) * kStep;
  return steps < 0 ? scaled(-measure) : scaled(measure);
}

WordSpace wordSpace() { return kWordSpace; }

WordSpace wordSpaceAfterCapital() {
  return {kWordSpace.width, kWordSpace.stretch * 999 / 1000, kWordSpace.shrink * 1000 / 999};
}

}  // namespace silpack::reymont::roman_font
