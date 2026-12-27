#include "files/reymont/reymont_format.h"

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>

#include "core/symbols/symbol_coder.h"
#include "files/reymont/layout_coder.h"
#include "files/reymont/novel.h"
#include "files/reymont/text_model.h"

namespace silpack::reymont {
namespace {

class TextFormat final : public FileFormat {
 public:
  std::unique_ptr<FileModel> makeModel(const History& history) const override {
    return std::make_unique<TextModel>(history);
  }
};

std::string_view asText(ByteView bytes) { return {reinterpret_cast<const char*>(bytes.data()), bytes.size()}; }

/// Swaps characters that TeX's fonts have in odd places with some that do not occur, so that all
/// letters look like letters to the model, and nothing else does. Doing it twice undoes it.
Bytes swapLetters(ByteView text) {
  constexpr std::uint8_t kFi = 014, kFl = 015, kOpeningQuote = 0377;
  Bytes swapped(text.begin(), text.end());
  for (std::uint8_t& c : swapped) {
    for (const auto [a, b] : {std::pair{kFi, std::uint8_t{0xFC}}, {kFl, std::uint8_t{0xFD}}, {kOpeningQuote, std::uint8_t{'`'}}}) {
      if (c == a || c == b) {
        c = c == a ? b : a;
        break;
      }
    }
  }
  return swapped;
}

void encodePart(std::string_view part, const FileFormat& format, ArithmeticEncoder& encoder, bool isNovel) {
  const Bytes bytes = isNovel ? swapLetters({reinterpret_cast<const std::uint8_t*>(part.data()), part.size()})
                              : Bytes(part.begin(), part.end());
  SymbolEncoder(encoder).codeEvenly(static_cast<std::uint32_t>(bytes.size()), 32);
  format.encode(bytes, encoder);
}

std::string decodePart(const FileFormat& format, ArithmeticDecoder& decoder, bool isNovel) {
  const std::size_t size = SymbolDecoder(decoder).codeEvenly(0, 32);
  Bytes bytes = format.decode(decoder, size);
  if (isNovel) bytes = swapLetters(bytes);
  return {bytes.begin(), bytes.end()};
}

}  // namespace

bool ReymontFormat::matches(ByteView input) const { return unpack(asText(input)).has_value(); }

void ReymontFormat::encode(ByteView input, ArithmeticEncoder& encoder) const {
  Novel novel = unpack(asText(input)).value();
  encodePart(novel.text, TextFormat(), encoder, true);
  SymbolEncoder symbols(encoder);
  LayoutCoder(symbols, novel.text).code(novel.blocks);
  encodePart(novel.frame, FileFormat(), encoder, false);
}

Bytes ReymontFormat::decode(ArithmeticDecoder& decoder, std::size_t /*size*/) const {
  Novel novel;
  novel.text = decodePart(TextFormat(), decoder, true);
  SymbolDecoder symbols(decoder);
  LayoutCoder(symbols, novel.text).code(novel.blocks);
  novel.frame = decodePart(FileFormat(), decoder, false);
  const std::string file = packUp(novel);
  return {file.begin(), file.end()};
}

}  // namespace silpack::reymont
