#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <span>

#include "core/model/byte_network.h"
#include "files/webster/entry_state.h"

namespace silpack::webster {

// The mixers use both the full distribution and its strongest prediction.
template <typename Model>
class Forecast {
 public:
  Forecast() = default;
  explicit Forecast(std::size_t cells) : model_(cells) {}

  void next(std::uint8_t byte, const EntryState& state) {
    model_.next(byte, state);
    const auto p = chances();
    const auto best = std::max_element(p.begin(), p.end());
    favorite_ = static_cast<std::size_t>(best - p.begin());
    confidence_ = std::min<std::size_t>(static_cast<std::size_t>(*best * 8), 7);
  }
  std::span<const float> chances() const { return model_.chances(); }
  std::size_t confidence() const { return confidence_; }
  std::size_t favorite() const { return favorite_; }
  Model& model() { return model_; }
  void continueFrom(Forecast& other) {
    model_.continueFrom(other.model_);
    favorite_ = other.favorite_;
    confidence_ = other.confidence_;
  }

 private:
  Model model_;
  std::size_t favorite_ = 0;
  std::size_t confidence_ = 0;
};

// A byte network with hints from the dictionary about the next letter.
class SpellingForecast {
 public:
  explicit SpellingForecast(std::size_t cells = 144)
      : bytes_({.tokens = kHints, .cells = cells, .horizon = 64, .rate = 0.003f, .outputRate = 0.03f}) {}
  void next(std::uint8_t byte, const EntryState& state);
  SequenceNetwork& network() { return bytes_.network(); }
  std::span<const float> chances() const { return bytes_.chances(); }
  void continueFrom(SpellingForecast& other) {
    bytes_.continueFrom(other.bytes_);
    wasWord_ = other.wasWord_;
  }

 private:
  static constexpr std::uint32_t kHead = EntryState::kPlaces;
  static constexpr std::uint32_t kForeign = kHead + 256;
  static constexpr std::uint32_t kPart = kForeign + 256;
  static constexpr std::uint32_t kWord = kPart + 256;
  static constexpr std::uint32_t kPair = kWord + 8192;
  static constexpr std::uint32_t kTriple = kPair + 2048;
  static constexpr std::uint32_t kContinuation = kTriple + 4096;
  static constexpr std::uint32_t kHints = kContinuation + 1024;

  ByteNetwork bytes_;
  bool wasWord_ = false;
};

}  // namespace silpack::webster
