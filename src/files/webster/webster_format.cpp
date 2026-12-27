#include "files/webster/webster_format.h"

#include <algorithm>
#include <cstdint>
#include <string_view>

#include "core/symbols/symbol_coder.h"
#include "files/webster/dictionary_model.h"
#include "files/webster/line_wrapping.h"
#include "files/webster/markup_codes.h"
#include "files/webster/syllable_marks.h"

namespace silpack::webster {
namespace {

constexpr int kSizeBits = 32;

class EncodingFormat final : public FileFormat {
 public:
  explicit EncodingFormat(ByteView source) : source_(source) {}
  void write(ArithmeticEncoder& encoder) const { encodeBytes(source_, encoder); }
  std::unique_ptr<FileModel> makeModel(const History& history) const override {
    return std::make_unique<DictionaryModel>(history, source_);
  }

 private:
  ByteView source_;
};

}  // namespace

bool WebsterFormat::matches(ByteView input) const {
  constexpr std::string_view kTitle = "1913 Webster Unabridged Dictionary";
  const std::string_view start(reinterpret_cast<const char*>(input.data()),
                               std::min<std::size_t>(input.size(), 200));
  return start.find(kTitle) != std::string_view::npos && input.size() < (std::uint64_t{1} << (kSizeBits - 1));
}

Bytes condense(ByteView input) { return removeSyllableMarks(shortenMarkup(joinLines(input))); }

void WebsterFormat::encode(ByteView input, ArithmeticEncoder& encoder) const {
  const Bytes joined = joinLines(input);
  const Bytes marked = shortenMarkup(joined);
  const Bytes text = removeSyllableMarks(marked);
  SymbolEncoder coder(encoder);
  coder.codeEvenly(static_cast<std::uint32_t>(text.size()), kSizeBits);
  EncodingFormat(text).write(encoder);
  codeSyllableMarks(coder, text, marked);
  codeLineBreaks(coder, joined, input);
}

Bytes WebsterFormat::decode(ArithmeticDecoder& decoder, std::size_t) const {
  SymbolDecoder coder(decoder);
  const Bytes text = decodeBytes(decoder, coder.codeEvenly(0, kSizeBits));
  return codeLineBreaks(coder, expandMarkup(codeSyllableMarks(coder, text, {})), {});
}

std::unique_ptr<FileModel> WebsterFormat::makeModel(const History& history) const {
  return std::make_unique<DictionaryModel>(history);
}

}  // namespace silpack::webster
