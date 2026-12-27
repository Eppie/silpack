#include "files/dickens/dickens_format.h"

#include <algorithm>
#include <cstdint>
#include <memory>

#include "core/symbols/symbol_coder.h"
#include "files/dickens/english_model.h"
#include "files/dickens/line_wrap.h"
#include "files/dickens/word_codes.h"

namespace silpack::dickens {
namespace {

class TextFormat final : public FileFormat {
 public:
  std::unique_ptr<FileModel> makeModel(const History& history) const override {
    return std::make_unique<EnglishModel>(history);
  }
};

Bytes withoutCarriageReturns(ByteView input) {
  Bytes text;
  text.reserve(input.size());
  std::copy_if(input.begin(), input.end(), std::back_inserter(text), [](std::uint8_t c) { return c != '\r'; });
  return text;
}

Bytes withCarriageReturns(ByteView text) {
  Bytes input;
  input.reserve(text.size() + text.size() / 32);
  for (const std::uint8_t c : text) {
    if (c == '\n') input.push_back('\r');
    input.push_back(c);
  }
  return input;
}

}  // namespace

bool DickensFormat::matches(ByteView input) const {
  if (std::find(input.begin(), input.end(), '\n') == input.end()) return false;
  for (std::size_t i = 0; i < input.size(); ++i) {
    const bool lineEnd = i + 1 < input.size() && input[i + 1] == '\n';
    if ((input[i] == '\r') != lineEnd) return false;
  }
  return input.front() != '\n';
}

void DickensFormat::encode(ByteView input, ArithmeticEncoder& encoder) const {
  const Bytes text = withoutCarriageReturns(input);
  const Bytes unwrapped = unwrap(text);
  const Bytes coded = encodeWords(unwrapped);
  SymbolEncoder symbols(encoder);
  symbols.codeEvenly(static_cast<std::uint32_t>(coded.size()), 32);
  TextFormat().encode(coded, encoder);
  WrapCoder(symbols).code(unwrapped, text);
}

Bytes DickensFormat::decode(ArithmeticDecoder& decoder, std::size_t /*size*/) const {
  SymbolDecoder symbols(decoder);
  const std::size_t size = symbols.codeEvenly(0, 32);
  const Bytes unwrapped = decodeWords(TextFormat().decode(decoder, size));
  return withCarriageReturns(WrapCoder(symbols).code(unwrapped, {}));
}

}  // namespace silpack::dickens
