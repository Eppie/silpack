#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

#include "core/bytes.h"

namespace silpack::gif {

// A descriptor and its effective color table. The table refers to the input.
struct Image {
  std::size_t width, height;
  bool interlaced;
  ByteView colors;
  std::optional<std::uint8_t> transparent;
  int lzwMinimumCodeSize;
};

struct DataSubBlocks {
  Bytes sizes;
  Bytes data;
};

// Walk either a complete GIF or an outline where each image's data was
// replaced. Copy the unchanged parts to 'output' when one is supplied.
class Reader {
 public:
  explicit Reader(ByteView input, Bytes* output = nullptr) : input_(input), output_(output) {}
  enum class Signature { kGif, kGif8 };
  bool header(Signature signature);
  /// Stops at the first sub-block. A missing image means trailer or error.
  std::optional<Image> nextImage();
  bool ended() const { return ended_; }

  bool readBlocks(DataSubBlocks& blocks) { return transferBlocks(&blocks, false); }
  bool copyBlocks() { return transferBlocks(nullptr, false); }
  ByteView rest() const { return input_; }
  ByteView take(std::size_t count);

 private:
  ByteView copy(std::size_t count);
  bool transferBlocks(DataSubBlocks* blocks, bool control);
  ByteView input_;
  Bytes* output_;
  ByteView globalColorTable_;
  std::optional<std::uint8_t> transparent_;
  bool ended_ = false;
};

/// Each block starts with its size. The last block is empty.
template <typename SizeAt>
void appendBlocks(Bytes& file, ByteView data, SizeAt sizeAt) {
  for (std::size_t i = 0; !data.empty(); ++i) {
    const auto size = std::clamp<std::size_t>(sizeAt(i), 1, 255);
    const ByteView block = data.first(std::min(size, data.size()));
    file.push_back(static_cast<std::uint8_t>(block.size()));
    file.insert(file.end(), block.begin(), block.end());
    data = data.subspan(block.size());
  }
  file.push_back(0);
}

constexpr std::uint32_t kMaxCodes = 4096;

// Some writers clear the table early or use a shorter phrase than usual.
struct LzwException {
  std::uint32_t step = 0;    // codes before this one, excluding the initial clear
  std::uint32_t length = 0;  // pixels in this phrase, or 0 for a clear
};

struct LzwTrace {
  std::uint32_t spareBytes = 0;
  std::vector<LzwException> exceptions;
};

/// Returns pixels in file order. Recording exceptions requires an initial clear.
std::optional<Bytes> decodeLzw(ByteView packed, const Image& image, LzwTrace* trace = nullptr);
/// The dictionary limit includes the literal colors, clear and end codes, up to kMaxCodes.
Bytes encodeLzw(ByteView pixels, int lzwMinimumCodeSize, std::uint32_t limit = kMaxCodes,
                std::span<const LzwException> exceptions = {});

}  // namespace silpack::gif
