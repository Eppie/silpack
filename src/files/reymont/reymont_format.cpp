#include "files/all_formats.h"

#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <utility>

#include "core/coding/byte_stream.h"
#include "core/symbols/symbol_coder.h"
#include "files/reymont/pdf_layout_coder.h"
#include "files/reymont/novel.h"
#include "files/reymont/pdf_frame.h"
#include "files/reymont/reymont_text_model.h"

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

std::string_view asText(ByteView bytes) {
  return {reinterpret_cast<const char*>(bytes.data()), bytes.size()};
}

void encodePart(ByteView bytes, ArithmeticEncoder& encoder,
                const ModelFactory& model = makeModel<FileModel>) {
  SymbolEncoder(encoder).codeEvenly(static_cast<std::uint32_t>(bytes.size()), 32);
  encodeBytes(bytes, encoder, model);
}

Bytes decodePart(ArithmeticDecoder& decoder, const ModelFactory& model = makeModel<FileModel>) {
  const std::size_t size = SymbolDecoder(decoder).codeEvenly(0, 32);
  return decodeBytes(decoder, size, model);
}

bool tryEncode(ByteView input, ArithmeticEncoder& encoder) {
  auto parsed = unpack(asText(input));
  if (!parsed) return false;
  Novel& novel = *parsed;
  // Check the inverse before writing any bits. An ambiguous font header
  // in a different PDF can always fall back to the ordinary byte model.
  std::string frame = novel.frame;
  convertType1(frame, false);
  std::string check = frame;
  convertType1(check, true);
  if (check != novel.frame) return false;
  encodePart(swapLetters({novel.text.begin(), novel.text.end()}), encoder, makeModel<ReymontTextModel>);
  SymbolEncoder symbols(encoder);
  PdfLayoutCoder(symbols, novel.text).code(novel.blocks);
  encodePart({reinterpret_cast<const std::uint8_t*>(frame.data()), frame.size()}, encoder);
  return true;
}

Bytes decode(ArithmeticDecoder& decoder, std::size_t /*size*/) {
  Novel novel;
  novel.text = asText(swapLetters(decodePart(decoder, makeModel<ReymontTextModel>)));
  SymbolDecoder symbols(decoder);
  PdfLayoutCoder(symbols, novel.text).code(novel.blocks);
  novel.frame = asText(decodePart(decoder));
  convertType1(novel.frame, true);
  const std::string file = packUp(novel);
  return {file.begin(), file.end()};
}

}  // namespace

// The Silesia file `reymont`: "Chłopi", a novel by Władysław Reymont, as an uncompressed PDF file
// made by pdfTeX.
const FileFormat kFormat{tryEncode, decode};

}  // namespace silpack::reymont
