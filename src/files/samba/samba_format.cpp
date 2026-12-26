#include "files/samba/samba_format.h"

#include <functional>
#include <future>
#include <memory>
#include <utility>
#include <vector>

#include "core/input/tar.h"
#include "core/symbols/number_model.h"
#include "core/symbols/symbol_coder.h"
#include "files/samba/package.h"
#include "files/samba/picture_coder.h"
#include "files/samba/text_model.h"

namespace silpack::samba {
namespace {

class TextFormat final : public FileFormat {
 public:
  explicit TextFormat(std::vector<Section> sections) : sections_(std::move(sections)) {}
  std::unique_ptr<FileModel> makeModel(const History& history) const override {
    return std::make_unique<TextModel>(history, sections_);
  }

 private:
  std::vector<Section> sections_;
};

class SizeCoder {
 public:
  explicit SizeCoder(SymbolCoder& coder) : coder_(coder) {}

  template <typename Number>
  void code(Number& size, std::uint64_t context1, std::uint64_t context2 = 0) {
    size = static_cast<Number>(model_.code(coder_, static_cast<std::int64_t>(size), context1, context2));
  }
  template <typename List>
  void codeLength(List& list, std::uint64_t context1, std::uint64_t context2 = 0) {
    std::size_t size = list.size();
    code(size, context1, context2);
    list.resize(size);
  }

 private:
  SymbolCoder& coder_;
  NumberModel model_;
};

/// Codes the sizes that planText() and others need.
void codeSizes(SymbolCoder& coder, Package& package) {
  SizeCoder sizes(coder);
  sizes.codeLength(package.headers, 0);
  sizes.codeLength(package.frames, 0);
  sizes.codeLength(package.pdfs, 1);
  for (Pdf& pdf : package.pdfs) {
    sizes.codeLength(pdf.frame, 2);
    sizes.codeLength(pdf.streams, 3);
    int level = 0;
    for (PdfStream& stream : pdf.streams) {
      sizes.code(stream.level, 4, static_cast<unsigned>(level));
      level = stream.level;
      sizes.codeLength(stream.content, 5, static_cast<unsigned>(level));
    }
  }
}

void codePictures(SymbolCoder& coder, std::vector<Gif>& gifs) {
  PictureCoder pictures(coder);
  for (Gif& gif : gifs) {
    for (GifPicture& picture : gif.pictures) pictures.code(picture);
  }
}

// The parts that do not depend on each other are coded at the same time, each into a
// stream of its own.
template <typename Task>
void runTogether(const std::vector<Task>& tasks) {
  std::vector<std::future<void>> running;
  for (const Task& task : tasks) running.push_back(std::async(std::launch::async, task));
  for (std::future<void>& task : running) task.get();
}

}  // namespace

bool SambaFormat::matches(ByteView input) const { return unpack(input).has_value(); }

void SambaFormat::encode(ByteView input, ArithmeticEncoder& encoder) const {
  Package package = unpack(input).value();
  SymbolEncoder symbols(encoder);
  codeSizes(symbols, package);

  std::vector<Bytes> streams(4);
  const auto encodeWith = [&](std::size_t stream, const std::function<void(ArithmeticEncoder&)>& encodePart) {
    return [&output = streams[stream], encodePart] {
      ArithmeticEncoder partEncoder(output);
      encodePart(partEncoder);
      partEncoder.finish();
    };
  };
  Bytes start = package.headers;
  start.insert(start.end(), package.frames.begin(), package.frames.end());
  runTogether<std::function<void()>>({
      encodeWith(0, [&](ArithmeticEncoder& e) { encodeBytes(start, e); }),
      encodeWith(1, [&](ArithmeticEncoder& e) { TextFormat(package.sections).encode(package.text, e); }),
      encodeWith(2, [&](ArithmeticEncoder& e) { encodeBytes(package.tables, e); }),
      encodeWith(3,
                 [&](ArithmeticEncoder& e) {
                   SymbolEncoder partSymbols(e);
                   codePictures(partSymbols, package.gifs);
                 }),
  });
  SizeCoder sizes(symbols);
  for (Bytes& stream : streams) sizes.codeLength(stream, 0);
  for (const Bytes& stream : streams) {
    for (const std::uint8_t byte : stream) symbols.codeEvenly(byte, 8);
  }
}

Bytes SambaFormat::decode(ArithmeticDecoder& decoder, std::size_t size) const {
  SymbolDecoder symbols(decoder);
  Package package;
  codeSizes(symbols, package);
  std::vector<Bytes> streams(4);
  SizeCoder sizes(symbols);
  for (Bytes& stream : streams) sizes.codeLength(stream, 0);
  for (Bytes& stream : streams) {
    for (std::uint8_t& byte : stream) byte = static_cast<std::uint8_t>(symbols.codeEvenly(0, 8));
  }

  // The headers say what there is, and the frames what the pictures are like.
  ArithmeticDecoder startDecoder(streams[0]);
  const std::size_t headersSize = package.headers.size();
  const Bytes start = decodeBytes(startDecoder, headersSize + package.frames.size());
  const auto middle = start.begin() + static_cast<std::ptrdiff_t>(headersSize);
  package.headers.assign(start.begin(), middle);
  package.frames.assign(middle, start.end());
  planText(package);
  readFrames(package);

  runTogether<std::function<void()>>({
      [&] {
        ArithmeticDecoder partDecoder(streams[1]);
        package.text = TextFormat(package.sections).decode(partDecoder, package.text.size());
        readPdfs(package);
      },
      [&] {
        ArithmeticDecoder partDecoder(streams[2]);
        package.tables = decodeBytes(partDecoder, package.tables.size());
      },
      [&] {
        ArithmeticDecoder partDecoder(streams[3]);
        SymbolDecoder partSymbols(partDecoder);
        codePictures(partSymbols, package.gifs);
      },
  });
  return packUp(package, size);
}

}  // namespace silpack::samba
