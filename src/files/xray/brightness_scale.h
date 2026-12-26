#pragma once

#include <algorithm>
#include <array>
#include <cstddef>

namespace silpack::xray {

// Something that affects all pixels may affect dark ones more than bright ones, or the other way
// around. This learns by how much to scale it.
class BrightnessScale {
 public:
  float at(float brightness) const {
    const float position = std::clamp(brightness / kStep, 0.0f, static_cast<float>(kLevels) - 1.01f);
    const auto level = static_cast<std::size_t>(position);
    const float part = position - static_cast<float>(level);
    return levels_[level].scale() * (1.0f - part) + levels_[level + 1].scale() * part;
  }

  /// The effect was thought to be `expected` before scaling, and appears to have been `actual`.
  void learn(float brightness, float expected, float actual) {
    const float nearest = std::clamp(brightness / kStep + 0.5f, 0.0f, static_cast<float>(kLevels) - 1.0f);
    Level& level = levels_[static_cast<std::size_t>(nearest)];
    level.products += expected * actual;
    level.squares += expected * expected;
  }

 private:
  static constexpr std::size_t kLevels = 20;
  static constexpr float kStep = 200.0f;

  struct Level {
    float products = 20.0f;
    float squares = 20.0f;

    float scale() const { return products / squares; }
  };

  std::array<Level, kLevels> levels_{};
};

}  // namespace silpack::xray
