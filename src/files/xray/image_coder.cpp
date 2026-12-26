#include "files/xray/image_coder.h"

#include <array>

namespace silpack::xray {
namespace {

constexpr std::array<ExpertOptions, 8> kFirstExperts = {{
    {.local = {.keepColumn = 0.95f, .keepRow = 0.93f}},
    {.pixels = 6, .blocks = 9, .errors = 0, .local = {.keepColumn = 0.9f, .keepRow = 0.87f}},
    {.pixels = 30, .errors = 16, .local = {.keepColumn = 0.97f, .keepRow = 0.96f}},
    {.pixels = 20, .blocks = 0, .errors = 0, .limit = 20.0f, .local = {.keepColumn = 0.94f, .keepRow = 0.9f}},
    {.limit = 8.0f, .local = {.keepColumn = 0.93f, .keepRow = 0.9f}},
    {.pixels = 30, .errors = 93, .limit = 3.0f, .isLocal = false, .ridge = 100.0f},
    {.pixels = 30, .errors = 93, .limit = 3.0f, .isLocal = false, .byMirror = true, .memory = 200000.0f},
    {.pixels = 30, .errors = 16, .limit = 3.0f, .isLocal = false, .levels = 24, .memory = 30000.0f, .ridge = 100.0f},
}};

constexpr std::array<ExpertOptions, PixelCoder::kExperts> kSecondExperts = {{
    {.pixels = 20, .errors = 93, .limit = 3.0f, .isLocal = false, .ridge = 600.0f},
    {.limit = 3.0f, .isLocal = false, .levels = 10, .byMirror = true, .ridge = 600.0f},
    {.limit = 3.0f, .isLocal = false, .levels = 24, .memory = 30000.0f, .ridge = 300.0f},
    {.limit = 3.0f, .local = {.keepColumn = 0.98f, .keepRow = 0.98f, .ridge = 200.0f}},
    {.pixels = 0, .blocks = 0, .errors = 0, .limit = 3.0f, .local = {.keepColumn = 0.96f, .keepRow = 0.96f, .ridge = 200.0f}},
}};

}  // namespace

ImageCoder::ImageCoder(SymbolCoder& coder, std::size_t width)
    : image_(width),
      firstSpread_(width),
      first_(width, kFirstExperts, 0, 20.0f),
      second_(width, kSecondExperts, kFirstExperts.size(), 1.0f),
      pixels_(coder) {}

int ImageCoder::code(int pixel) {
  const std::size_t x = image_.x();
  const std::size_t y = image_.y();
  Estimate estimate;
  estimate.center = (2.0f * (image_.at(0, -1) + image_.at(1, 0)) + image_.at(1, -1) + image_.at(1, 1)) / 6.0f;
  estimate.spread = firstSpread_.spread(x, y, estimate.center, 0.0f);

  const Estimate better = first_.improve(image_, estimate, {});
  const Estimate best = second_.improve(image_, better, first_.predictions());
  pixel = pixels_.code(pixel, best, second_.predictions().first<PixelCoder::kExperts>(), y % Stage::kMirrors);

  const auto value = static_cast<float>(pixel);
  firstSpread_.learn(value - estimate.center);
  first_.learn(value);
  second_.learn(value);
  image_.add(value);
  return pixel;
}

}  // namespace silpack::xray
