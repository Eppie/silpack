#include "files/all_formats.h"

#include <algorithm>
#include <cstdint>
#include <limits>
#include <memory>
#include <stdexcept>

#include "core/coding/byte_stream.h"
#include "core/symbols/symbol_coder.h"
#include "files/dickens/english_model.h"
#include "files/dickens/line_wrap.h"
#include "files/dickens/word_codes.h"

namespace silpack::dickens {
namespace {

Bytes withoutCarriageReturns(ByteView input) {
  Bytes text;
  text.reserve(input.size());
  std::copy_if(input.begin(), input.end(), std::back_inserter(text),
               [](std::uint8_t c) { return c != '\r'; });
  return text;
}

Bytes withCarriageReturns(ByteView text, std::size_t size) {
  const auto breaks = static_cast<std::size_t>(std::ranges::count(text, '\n'));
  if (!breaks || text.size() > size || breaks != size - text.size())
    throw std::runtime_error("invalid Dickens line count");
  Bytes input;
  input.reserve(size);
  for (const std::uint8_t c : text) {
    if (c == '\r') throw std::runtime_error("unexpected Dickens carriage return");
    if (c == '\n') input.push_back('\r');
    input.push_back(c);
  }
  return input;
}

bool matches(ByteView input) {
  if (std::find(input.begin(), input.end(), '\n') == input.end()) return false;
  for (std::size_t i = 0; i < input.size(); ++i) {
    const bool lineEnd = i + 1 < input.size() && input[i + 1] == '\n';
    if ((input[i] == '\r') != lineEnd) return false;
  }
  return input.front() != '\n';
}

bool tryEncode(ByteView input, ArithmeticEncoder& encoder) {
  if (!matches(input)) return false;
  const Bytes text = withoutCarriageReturns(input);
  const Bytes unwrapped = unwrap(text);
  const Bytes coded = encodeWords(unwrapped);
  if (coded.size() > std::numeric_limits<std::uint32_t>::max()) return false;
  SymbolEncoder symbols(encoder);
  symbols.codeEvenly(static_cast<std::uint32_t>(coded.size()), 32);
  encodeBytes(coded, encoder, makeModel<EnglishModel>);
  WrapCoder(symbols).code(unwrapped, text, text.size());
  return true;
}

Bytes decode(ArithmeticDecoder& decoder, std::size_t size) {
  SymbolDecoder symbols(decoder);
  const std::size_t codedSize = symbols.codeEvenly(0, 32);
  // At most four bytes per character (capital, class, two number bytes).
  // The original text also contains at least one removed carriage return.
  if (!codedSize || (std::uint64_t{codedSize} + 3) / 4 >= size)
    throw std::runtime_error("invalid Dickens word stream size");
  const Bytes unwrapped = decodeWords(decodeBytes(decoder, codedSize, makeModel<EnglishModel>), size - 1);
  return withCarriageReturns(WrapCoder(symbols).code(unwrapped, {}, size - 1), size);
}

}  // namespace

// The Silesia file `dickens`: novels by Charles Dickens, as plain text from Project Gutenberg,
// with lines wrapped to a width and ended by CR LF. Any text with CR LF line ends works.
const FileFormat kFormat{tryEncode, decode};

}  // namespace silpack::dickens
