#include "files/samba/samba_format.h"

#include <utility>

#include "core/symbols/number_model.h"
#include "core/symbols/symbol_coder.h"
#include "files/samba/package.h"
#include "files/samba/picture_coder.h"

namespace silpack::samba {
namespace {

// Codes everything in the package but its text.
class PackageCoder {
 public:
  explicit PackageCoder(SymbolCoder& coder) : coder_(coder) {}

  /// Codes what it takes to decode the text and to find the parts in it.
  void codeSizes(Package& package, std::size_t& textSize) {
    codeSize(package.files, 0);
    codeSize(textSize, 0);
    codeLength(package.pdfs, 1);
    for (Pdf& pdf : package.pdfs) {
      codeLength(pdf.frame, 2);
      codeLength(pdf.streams, 3);
      int level = 0;
      for (PdfStream& stream : pdf.streams) {
        stream.level = level = static_cast<int>(sizes_.code(coder_, stream.level, 4, static_cast<unsigned>(level)));
        codeLength(stream.content, 5, static_cast<unsigned>(level));
      }
    }
  }

  void codePictures(Package& package) {
    PictureCoder pictures(coder_);
    for (Gif& gif : package.gifs) {
      for (GifPicture& picture : gif.pictures) pictures.code(picture);
    }
  }

 private:
  void codeSize(std::size_t& size, std::uint64_t context1, std::uint64_t context2 = 0) {
    size = static_cast<std::size_t>(sizes_.code(coder_, static_cast<std::int64_t>(size), context1, context2));
  }
  template <typename List>
  void codeLength(List& list, std::uint64_t context1, std::uint64_t context2 = 0) {
    std::size_t size = list.size();
    codeSize(size, context1, context2);
    list.resize(size);
  }

  SymbolCoder& coder_;
  NumberModel sizes_;
};

}  // namespace

bool SambaFormat::matches(ByteView input) const { return unpack(input).has_value(); }

void SambaFormat::encode(ByteView input, ArithmeticEncoder& encoder) const {
  Package package = unpack(input).value();
  SymbolEncoder symbols(encoder);
  PackageCoder coder(symbols);
  std::size_t textSize = package.text.size();
  coder.codeSizes(package, textSize);
  encodeBytes(package.text, encoder);
  coder.codePictures(package);
}

Bytes SambaFormat::decode(ArithmeticDecoder& decoder, std::size_t size) const {
  SymbolDecoder symbols(decoder);
  PackageCoder coder(symbols);
  Package package;
  std::size_t textSize = 0;
  coder.codeSizes(package, textSize);
  package.text = decodeBytes(decoder, textSize);
  readText(package);
  coder.codePictures(package);
  return packUp(package, size);
}

}  // namespace silpack::samba
