#pragma once

#include <array>
#include <cstdint>
#include <span>
#include <vector>

#include "core/file_model.h"
#include "core/hash.h"
#include "core/model/byte_network.h"

namespace silpack::mozilla {

// Data left after extracting pointers and large character tables. An array can
// repeat a pattern at the same byte of each element, even when the other
// bytes change. Try element widths from 2 to 16 bytes.
class BinaryModel final : public FileModel {
 public:
  using FileModel::FileModel;

  int tableBits() const override { return 18; }
  std::size_t byteForecasts() const override { return 1; }
  std::span<const float> byteForecast(std::size_t) const override { return network_.chances(); }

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
  }

 private:
  ByteNetwork network_{{.tokens = 8192, .cells = 32, .horizon = 64, .outputRate = 0.03f}};
};

}  // namespace silpack::mozilla
