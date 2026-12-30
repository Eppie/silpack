#include "files/all_formats.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <limits>
#include <memory>
#include <stdexcept>
#include <string_view>
#include <type_traits>

#include "core/array.h"
#include "core/fail.h"
#include "core/model/context_mixing_predictor.h"
#include "core/progress.h"
#include "core/symbols/symbol_coder.h"
#include "files/dickens/book_style.h"
#include "files/dickens/dialogue_correction.h"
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
    fail("invalid Dickens line count");
  Bytes input;
  input.reserve(size);
  for (const std::uint8_t c : text) {
    if (c == '\r') fail("unexpected Dickens carriage return");
    if (c == '\n') input.push_back('\r');
    input.push_back(c);
  }
  return input;
}

/// Whether at least one word in 12 is among the most common ones in English. In novels it is one in 6.
bool isEnglish(ByteView input) {
  constexpr std::array<std::string_view, 6> kCommon = {"the", "and", "of", "to", "a", "in"};
  constexpr std::size_t kLongest = 3;
  std::size_t words = 0, common = 0, length = 0;
  std::array<char, kLongest> word{};
  const auto finish = [&] {
    if (length == 0) return;
    ++words;
    if (length <= kLongest) common += std::ranges::count(kCommon, std::string_view(word.data(), length)) != 0;
    length = 0;
  };
  for (const std::uint8_t c : input) {
    const auto lower = static_cast<std::uint8_t>(c >= 'A' && c <= 'Z' ? c + 32 : c);
    if ((lower < 'a' || lower > 'z') && c < 128) {
      finish();
      continue;
    }
    if (length < kLongest) word[length] = static_cast<char>(lower);
    ++length;
  }
  finish();
  return words > 0 && common * 12 >= words;
}

bool matches(ByteView input) {
  if (std::find(input.begin(), input.end(), '\n') == input.end()) return false;
  for (std::size_t i = 0; i < input.size(); ++i) {
    const bool lineEnd = i + 1 < input.size() && input[i + 1] == '\n';
    if ((input[i] == '\r') != lineEnd) return false;
  }
  return input.front() != '\n' && isEnglish(input);
}

template <bool encode>
void codeText(Bytes& bytes, std::conditional_t<encode, ArithmeticEncoder, ArithmeticDecoder>& coder) {
  progress::Stream progress(bytes.size());
  ContextMixingPredictor predictor(makeModel<EnglishModel>);
  DialogueCorrection dialogue;
  for (auto& byte : bytes) {
    dialogue.beginByte();
    for (int shift = 7; shift >= 0; --shift) {
      const auto probability = dialogue.predict(predictor.p1());
      int bit;
      if constexpr (encode) {
        bit = (byte >> shift) & 1;
        coder.encode(bit, probability);
      } else {
        bit = coder.decode(probability);
        byte = static_cast<std::uint8_t>(byte * 2 + bit);
      }
      predictor.update(bit);
      dialogue.learn(bit);
    }
    dialogue.endByte(byte);
    progress.advance();
  }
}

bool tryEncode(ByteView input, ArithmeticEncoder& encoder) {
  if (!matches(input)) return false;
  const Bytes text = withoutCarriageReturns(input);
  const Bytes unwrapped = unwrap(text);
  Array<unsigned> styles;
  Bytes normalized = book::transform(unwrapped, false, [&](ByteView body) {
    styles.push_back(book::style(body));
    return styles.back();
  });
  // The reader finds the body markers again after decoding the words.
  // Verify the same boundaries and every exchange, even on atypical input.
  std::size_t used = 0;
  const auto check = [&](ByteView) {
    const auto i = used++;
    return i < styles.size() ? styles[i] : 0u;
  };
  if (normalized.size() >= input.size() || book::transform(normalized, true, check) != unwrapped ||
      used != styles.size()) {
    normalized = unwrapped;
    std::ranges::fill(styles, 0u);
  }
  Bytes coded = encodeWords(normalized);
  if (coded.size() > std::numeric_limits<std::uint32_t>::max()) return false;
  SymbolEncoder symbols(encoder);
  symbols.codeEvenly(static_cast<std::uint32_t>(coded.size()), 32);
  codeText<true>(coded, encoder);
  for (const auto style : styles) symbols.codeEvenly(style, 4);
  WrapCoder(symbols).code(unwrapped, text, text.size());
  return true;
}

Bytes decode(ArithmeticDecoder& decoder, std::size_t size) {
  SymbolDecoder symbols(decoder);
  const std::size_t codedSize = symbols.codeEvenly(0, 32);
  // At most four bytes per character (capital, class, two number bytes).
  // The original text also contains at least one removed carriage return.
  if (!codedSize || (std::uint64_t{codedSize} + 3) / 4 >= size)
    fail("invalid Dickens word stream size");
  Bytes coded(decoder.checkedSize(codedSize));
  codeText<false>(coded, decoder);
  const Bytes normalized = decodeWords(coded, size - 1);
  const Bytes unwrapped =
      book::transform(normalized, true, [&](ByteView) { return symbols.codeEvenly(0, 4); });
  if (unwrapped.size() >= size) fail("invalid Dickens body length");
  return withCarriageReturns(WrapCoder(symbols).code(unwrapped, {}, size - 1), size);
}

}  // namespace

// The Silesia file `dickens`: novels by Charles Dickens, as plain text from Project Gutenberg,
// with lines wrapped to a width and ended by CR LF. Any English text with CR LF line ends works.
const FileFormat kFormat{tryEncode, decode};

}  // namespace silpack::dickens
