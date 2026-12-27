#include "files/reymont/reymont_format.h"

#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <utility>

#include "core/symbols/symbol_coder.h"
#include "files/reymont/layout_coder.h"
#include "files/reymont/novel.h"
#include "files/reymont/text_model.h"

namespace silpack::reymont {
namespace {

/// Swaps characters that TeX's fonts have in odd places with some that do not occur, so that all
/// letters look like letters to the model, and nothing else does. Doing it twice undoes it.
Bytes swapLetters(Bytes text) {
  constexpr std::array<std::pair<std::uint8_t, std::uint8_t>, 3> kSwaps = {
      {{014, 0xFC},    // the letters fi in one
       {015, 0xFD},    // fl
       {0377, '`'}}};  // an opening quote
  for (std::uint8_t& c : text) {
    for (const auto& [a, b] : kSwaps) {
      if (c == a || c == b) {
        c = c == a ? b : a;
        break;
      }
    }
  }
  return text;
}

class TextFormat final : public FileFormat {
 public:
  Bytes prepare(ByteView text) const override { return swapLetters({text.begin(), text.end()}); }
  Bytes restore(Bytes prepared) const override { return swapLetters(std::move(prepared)); }
  std::unique_ptr<FileModel> makeModel(const History& history) const override {
    return std::make_unique<TextModel>(history);
  }
};

std::string_view asText(ByteView bytes) {
  return {reinterpret_cast<const char*>(bytes.data()), bytes.size()};
}

void encodePart(const std::string& part, const FileFormat& format, ArithmeticEncoder& encoder) {
  SymbolEncoder(encoder).codeEvenly(static_cast<std::uint32_t>(part.size()), 32);
  format.encode({reinterpret_cast<const std::uint8_t*>(part.data()), part.size()}, encoder);
}

std::string decodePart(const FileFormat& format, ArithmeticDecoder& decoder) {
  const std::size_t size = SymbolDecoder(decoder).codeEvenly(0, 32);
  const Bytes part = format.decode(decoder, size);
  return {part.begin(), part.end()};
}

}  // namespace

bool ReymontFormat::matches(ByteView input) const { return unpack(asText(input)).has_value(); }

void ReymontFormat::encode(ByteView input, ArithmeticEncoder& encoder) const {
  Novel novel = unpack(asText(input)).value();
  encodePart(novel.text, TextFormat(), encoder);
  SymbolEncoder symbols(encoder);
  LayoutCoder(symbols, novel.text).code(novel.blocks);
  encodePart(novel.frame, FileFormat(), encoder);
}

Bytes ReymontFormat::decode(ArithmeticDecoder& decoder, std::size_t /*size*/) const {
  Novel novel;
  novel.text = decodePart(TextFormat(), decoder);
  SymbolDecoder symbols(decoder);
  LayoutCoder(symbols, novel.text).code(novel.blocks);
  novel.frame = decodePart(FileFormat(), decoder);
  const std::string file = packUp(novel);
  return {file.begin(), file.end()};
}

}  // namespace silpack::reymont
