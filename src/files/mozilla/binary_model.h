#pragma once

#include <array>
#include <cstdint>
#include <span>
#include <vector>

#include "core/file_model.h"
#include "core/hash.h"
#include "core/model/byte_network.h"
#include "core/symbols/value_history.h"

namespace silpack::mozilla {

// Data left after extracting pointers and large character tables. An array can
// repeat a pattern at the same byte of each element, even when the other
// bytes change. Try element widths from 2 to 16 bytes.
class BinaryModel final : public FileModel {
 public:
  using FileModel::FileModel;

  bool calibrate() const override { return true; }
  LearningRates learningRates() const override { return {.feedbackFraction = 0.75f, .normalize = true}; }
  int tableBits() const override { return 18; }
  std::size_t byteForecasts() const override { return 2; }
  std::span<const float> byteForecast(std::size_t i) const override {
    if (i && !values_.probabilities().empty()) return values_.probabilities();
    return network_.probabilities();
  }

  std::vector<Context> contexts() const override {
    std::vector<Context> result;
    for (const unsigned stride : {2u, 4u, 8u, 16u}) {
      const auto previous = [this, stride](unsigned count) -> std::uint64_t {
        const auto& bytes = history_.bytes();
        const auto distance = stride * count;
        return bytes.size() < distance ? 256u : bytes[bytes.size() - distance];
      };
      result.push_back({"previous element", [=] { return hashOf({previous(1)}); }});
      result.push_back({"previous elements", [=] { return hashOf({previous(1), previous(2)}); }});
      result.push_back(
          {"element and last byte", [=, this] { return hashOf({previous(1), history_.lastBytes() & 255}); }});
    }
    return result;
  }

  void next(std::uint8_t byte) override {
    // In addition to the bytes, show the network recent words, their high
    // nibbles, one byte of each adjacent pair and the current alignment.
    const auto key = [](std::uint64_t value) { return static_cast<std::uint32_t>(hashOf({value}) >> 53); };
    const std::uint64_t bytes = history_.lastBytes();
    const std::array<std::uint32_t, 7> hints = {
        key(bytes & 0xFFFF),
        2048 + key(bytes & 0xFFFFFFFF),
        4096 + key(bytes & 0xF0F0F0F0F0F0F0F0),
        6144 + key(bytes & 0x00FF00FF00FF00FF) / 2,
        7168 + static_cast<std::uint32_t>((bytes >> 8) & 255),
        7424 + static_cast<std::uint32_t>((bytes >> 24) & 255),
        7680 + static_cast<std::uint32_t>(history_.bytes().size() & 15)};
    network_.next(byte, hints);
    // Compare the network with recent bytes in the same position of
    // earlier array elements. An array may use elements several words wide.
    if (!values_.probabilities().empty()) values_.update(byte);
    std::array<std::uint64_t, 20> clues{};
    const auto& data = history_.bytes();
    std::size_t slot = 0;
    for (unsigned stride : {1u, 2u, 4u, 8u, 16u}) {
      const auto at = [&](unsigned i) {
        return data.size() >= stride * i ? data[data.size() - stride * i] : 256u;
      };
      clues[slot++] = hashOf({stride, 0, at(1)});
      clues[slot++] = hashOf({stride, 1, at(1), at(2)});
      clues[slot++] = hashOf({stride, 2, at(1), at(2), at(3), at(4)});
      clues[slot++] = hashOf({stride, 3, at(1), bytes & 65535});
    }
    values_.begin(clues, network_.probabilities());
  }

 private:
  ValueHistory values_;
  ByteNetwork network_{
      {.tokenCount = 8192, .hiddenSize = 80, .bpttWindow = 64, .outputLearningRate = 0.018f}};
};

}  // namespace silpack::mozilla
