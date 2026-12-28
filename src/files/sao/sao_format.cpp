#include "files/all_formats.h"

#include <optional>
#include <span>
#include <stdexcept>

#include "core/progress.h"
#include "core/symbols/symbol_coder.h"
#include "files/sao/star.h"
#include "files/sao/star_coder.h"

namespace silpack::sao {
namespace {

constexpr std::size_t kHeaderSize = 28;
constexpr std::size_t kSizeField = 24;  // where the header says how many bytes a star has

bool validSize(std::size_t size) {
  return size >= kHeaderSize + kStarSize && (size - kHeaderSize) % kStarSize == 0;
}

// Codes the parts of the file, in either direction.
class CatalogCoder {
 public:
  explicit CatalogCoder(SymbolCoder& coder) : coder_(coder), stars_(coder) {}

  void codeBytes(std::span<std::uint8_t> bytes) {
    for (std::uint8_t& byte : bytes) byte = static_cast<std::uint8_t>(coder_.codeEvenly(byte, 8));
  }

  void encodeStar(ByteView bytes, std::optional<Star> star) {
    coder_.code(isRegular_, star.has_value(), {0});
    if (star) {
      stars_.code(*star);
    } else {
      Bytes copy(bytes.begin(), bytes.end());
      codeBytes(copy);
    }
  }

  void decodeStar(Bytes& output) {
    if (coder_.code(isRegular_, 0, {0})) {
      Star star;
      stars_.code(star);
      writeStar(star, output);
    } else {
      Bytes bytes(kStarSize);
      codeBytes(bytes);
      output.insert(output.end(), bytes.begin(), bytes.end());
    }
  }

 private:
  SymbolCoder& coder_;
  StarCoder stars_;
  SymbolModel isRegular_{{.bits = 1, .contexts = 1}};
};

bool tryEncode(ByteView input, ArithmeticEncoder& encoder) {
  if (!validSize(input.size()) || input[kSizeField] != kStarSize) return false;
  const auto first = input.subspan(kHeaderSize, kStarSize);
  const auto star = readStar(first);
  if (!star) return false;
  SymbolEncoder symbols(encoder);
  CatalogCoder catalog(symbols);
  Bytes header(input.begin(), input.begin() + kHeaderSize);
  catalog.codeBytes(header);
  catalog.encodeStar(first, star);
  progress::Stream progress(input.size());
  for (std::size_t i = kHeaderSize + kStarSize; i < input.size(); i += kStarSize) {
    const auto record = input.subspan(i, kStarSize);
    catalog.encodeStar(record, readStar(record));
    progress.advance(kStarSize);
  }
  return true;
}

Bytes decode(ArithmeticDecoder& decoder, std::size_t size) {
  if (!validSize(size)) throw std::runtime_error("invalid SAO catalog size");
  SymbolDecoder symbols(decoder);
  CatalogCoder catalog(symbols);
  Bytes output(kHeaderSize);
  catalog.codeBytes(output);
  if (output[kSizeField] != kStarSize) throw std::runtime_error("invalid SAO record size");
  output.reserve(size);
  progress::Stream progress(size);
  while (output.size() < size) {
    catalog.decodeStar(output);
    progress.advance(kStarSize);
  }
  return output;
}

}  // namespace

// The Silesia file `sao`: 258,997 stars from the catalog of the Smithsonian Astrophysical
// Observatory. A header of 28 bytes is followed by 28 bytes per star.
const FileFormat kFormat{tryEncode, decode};

}  // namespace silpack::sao
