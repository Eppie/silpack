#include "files/samba/screenshot_coder.h"

#include <array>
#include <cstdint>
#include <limits>
#include <stdexcept>

#include "core/fail.h"

namespace silpack::samba {

void ScreenshotCoder::code(std::optional<Screenshot>& screenshot, std::size_t width, std::size_t height) {
  if (coder_.code(exists_, screenshot.has_value(), {0}) == 0) return;
  if (!screenshot) screenshot.emplace();
  codeAxis(screenshot->across, width);
  codeAxis(screenshot->down, height);
  if (screenshot->pixels.empty()) screenshot->resizeFor(width, height, coder_.limit());

  Bytes shades(screenshot->pixels.size());
  if (!screenshot->palette.empty()) {
    for (std::size_t i = 0; i < shades.size(); ++i) shades[i] = screenshot->palette[screenshot->pixels[i]];
  }
  codePalette(screenshot->palette);
  if (screenshot->palette.empty() && !shades.empty()) fail("missing screenshot palette");
  pixels_.codeScreenshot(shades, screenshot->width, screenshot->palette);

  std::array<std::uint8_t, 256> positions{};
  for (std::size_t i = 0; i < screenshot->palette.size(); ++i) positions[screenshot->palette[i]] = static_cast<std::uint8_t>(i);
  for (std::size_t i = 0; i < shades.size(); ++i) screenshot->pixels[i] = positions[shades[i]];
}

void ScreenshotCoder::codeAxis(Screenshot::Axis& axis, std::size_t pixels) {
  const auto number = [&](std::uint32_t value, std::uint64_t context) {
    return static_cast<std::uint32_t>(numbers_.codeBounded(coder_, value, std::numeric_limits<std::uint32_t>::max(), context));
  };
  const auto samples = static_cast<std::uint32_t>(pixels * Screenshot::kSamplesPerPixel);
  axis.offset = coder_.codeEvenly(axis.offset, 24);
  axis.step = number(axis.step, 0);
  axis.boxStart = number(axis.boxStart, 1);
  axis.boxEnd = samples - number(samples - axis.boxEnd, 2);
}

void ScreenshotCoder::codePalette(Bytes& palette) {
  std::array<bool, 256> isUsed{};
  for (const std::uint8_t shade : palette) isUsed[shade] = true;
  palette.clear();
  for (std::size_t shade = 0; shade < isUsed.size(); ++shade) {
    if (coder_.code(isInPalette_, isUsed[shade], {shade})) palette.push_back(static_cast<std::uint8_t>(shade));
  }
}

}  // namespace silpack::samba
