#include "files/sao/sao_format.h"

#include <optional>
#include <span>

#include "core/symbols/symbol_coder.h"
#include "files/sao/star.h"
#include "files/sao/star_coder.h"

namespace silpack::sao {
namespace {

constexpr std::size_t kHeaderSize = 28;
constexpr std::size_t kSizeField = 24;  // where the header says how many bytes a star has

// Codes the parts of the file, in either direction.
class CatalogCoder {
 public:
  explicit CatalogCoder(SymbolCoder& coder) : coder_(coder), stars_(coder) {}

  void codeBytes(std::span<std::uint8_t> bytes) {
    for (std::uint8_t& byte : bytes) byte = static_cast<std::uint8_t>(coder_.codeEvenly(byte, 8));
  }

  void encodeStar(ByteView bytes) {
    std::optional<Star> star = readStar(bytes);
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

}  // namespace

bool SaoFormat::matches(ByteView input) const {
  return input.size() >= kHeaderSize + kStarSize && (input.size() - kHeaderSize) % kStarSize == 0 &&
         input[kSizeField] == kStarSize && readStar(input.subspan(kHeaderSize, kStarSize));
}

void SaoFormat::encode(ByteView input, ArithmeticEncoder& encoder) const {
  SymbolEncoder symbols(encoder);
  CatalogCoder catalog(symbols);
  Bytes header(input.begin(), input.begin() + kHeaderSize);
  catalog.codeBytes(header);
  for (std::size_t i = kHeaderSize; i < input.size(); i += kStarSize) {
    catalog.encodeStar(input.subspan(i, kStarSize));
  }
}

Bytes SaoFormat::decode(ArithmeticDecoder& decoder, std::size_t size) const {
  SymbolDecoder symbols(decoder);
  CatalogCoder catalog(symbols);
  Bytes output(kHeaderSize);
  output.reserve(size);
  catalog.codeBytes(output);
  while (output.size() < size) catalog.decodeStar(output);
  return output;
}

}  // namespace silpack::sao
