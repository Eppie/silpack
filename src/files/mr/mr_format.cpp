#include "files/all_formats.h"

#include <algorithm>
#include <bit>
#include <optional>
#include <span>
#include <vector>

#include "core/coding/byte_stream.h"
#include "core/symbols/symbol_coder.h"
#include "files/mr/dicom.h"
#include "files/mr/slice_coder.h"

namespace silpack::mr {
namespace {

using Pixels = std::vector<std::uint16_t>;

constexpr int kSizeBits = 20;  // of the size of the header
constexpr int kBitsBits = 5;   // of the number of bits that a pixel needs

/// Codes the pixels after a header, in either direction.
void codePixels(SymbolCoder& coder, const ImageLayout& layout, Pixels& pixels) {
  const std::uint16_t highest =
      pixels.empty() ? std::uint16_t{0} : *std::max_element(pixels.begin(), pixels.end());
  const auto bits =
      static_cast<int>(coder.codeEvenly(static_cast<std::uint32_t>(std::bit_width(highest)), kBitsBits));
  SliceCoder slices(coder, layout, pixels.size(), std::max(bits, 1));
  const std::size_t sliceSize = layout.width * layout.height;
  for (std::size_t at = 0; at < pixels.size(); at += sliceSize) {
    slices.code(std::span(pixels).subspan(at, std::min(sliceSize, pixels.size() - at)));
  }
}

bool matches(ByteView input) {
  const std::optional<ImageLayout> layout = readHeader(input);
  return layout && layout->start < std::size_t{1} << kSizeBits;
}

void encode(ByteView input, ArithmeticEncoder& encoder) {
  const ImageLayout layout = *readHeader(input);
  SymbolEncoder coder(encoder);
  coder.codeEvenly(static_cast<std::uint32_t>(layout.start), kSizeBits);
  encodeBytes(input.first(layout.start), encoder);

  const ByteView images = input.subspan(layout.start);
  Pixels pixels(images.size() / 2);
  for (std::size_t i = 0; i < pixels.size(); ++i) {
    pixels[i] = static_cast<std::uint16_t>(images[2 * i] | images[2 * i + 1] << 8);
  }
  codePixels(coder, layout, pixels);
  if (images.size() % 2 == 1) coder.codeEvenly(images.back(), 8);
}

Bytes decode(ArithmeticDecoder& decoder, std::size_t size) {
  SymbolDecoder coder(decoder);
  Bytes output = decodeBytes(decoder, coder.codeEvenly(0, kSizeBits));
  const ImageLayout layout = *readHeader(output);

  Pixels pixels((size - layout.start) / 2);
  codePixels(coder, layout, pixels);
  output.reserve(size);
  for (const std::uint16_t pixel : pixels) {
    output.push_back(static_cast<std::uint8_t>(pixel & 0xFF));
    output.push_back(static_cast<std::uint8_t>(pixel >> 8));
  }
  if (output.size() < size) output.push_back(static_cast<std::uint8_t>(coder.codeEvenly(0, 8)));
  return output;
}

}  // namespace

// The Silesia file `mr`: magnetic resonance images of a head, in the DICOM format. A header
// describes the scan. The 19 slices follow, with 512 x 512 pixels of 16 bits each.
const FileFormat kFormat{matches, encode, decode};

}  // namespace silpack::mr
