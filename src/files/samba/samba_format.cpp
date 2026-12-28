#include "files/samba/samba_format.h"

#include <algorithm>
#include <atomic>
#include <functional>
#include <future>
#include <memory>
#include <thread>
#include <utility>
#include <vector>

#include "core/symbols/number_model.h"
#include "core/symbols/symbol_coder.h"
#include "files/samba/code_page_coder.h"
#include "files/samba/frame_coder.h"
#include "files/samba/header_list.h"
#include "files/samba/package.h"
#include "files/samba/picture_coder.h"
#include "files/samba/screenshot_coder.h"
#include "files/samba/screenshot_finder.h"
#include "files/samba/text_model.h"

namespace silpack::samba {
namespace {

class TextFormat final : public FileFormat {
 public:
  explicit TextFormat(std::vector<text::Section> sections) : sections_(std::move(sections)) {}
  std::unique_ptr<FileModel> makeModel(const History& history) const override {
    return std::make_unique<TextModel>(history, sections_);
  }

 private:
  std::vector<text::Section> sections_;
};

// Codes symbols and text into one stream, in either direction.
class StreamCoder {
 public:
  virtual ~StreamCoder() = default;
  virtual SymbolCoder& symbols() = 0;
  /// The text must have the right size.
  virtual void codeText(Bytes& text, const TextFormat& format) = 0;
};

class StreamEncoder final : public StreamCoder {
 public:
  explicit StreamEncoder(ArithmeticEncoder& encoder) : encoder_(encoder), symbols_(encoder) {}
  SymbolCoder& symbols() override { return symbols_; }
  void codeText(Bytes& text, const TextFormat& format) override { format.encode(text, encoder_); }

 private:
  ArithmeticEncoder& encoder_;
  SymbolEncoder symbols_;
};

class StreamDecoder final : public StreamCoder {
 public:
  explicit StreamDecoder(ArithmeticDecoder& decoder) : decoder_(decoder), symbols_(decoder) {}
  SymbolCoder& symbols() override { return symbols_; }
  void codeText(Bytes& text, const TextFormat& format) override { text = format.decode(decoder_, text.size()); }

 private:
  ArithmeticDecoder& decoder_;
  SymbolDecoder symbols_;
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

// The parts of the package. What is not known yet when decompressing is empty, or has the
// right size and is filled in.

/// The headers, and the sizes that planText() needs.
void codeStart(StreamCoder& coder, Package& package) {
  HeaderList list = splitHeaders(package.headers);
  SizeCoder sizes(coder.symbols());
  sizes.codeLength(list.first, 0);
  sizes.codeLength(list.names, 0);
  sizes.codeLength(list.numbers, 0);
  const TextFormat format({{list.first.size() + list.names.size(), text::TextKind::kPlain}});
  coder.codeText(list.first, format);
  coder.codeText(list.names, format);
  codeNumbers(coder.symbols(), list);
  package.headers = joinHeaders(list);

  sizes.codeLength(package.rewrittenSizes, 6);
  for (auto& size : package.rewrittenSizes) sizes.code(size, 7);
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

void codeTables(StreamCoder& coder, Package& package) {
  SizeCoder sizes(coder.symbols());
  Bytes text;
  for (CodePage& page : package.tables) {
    sizes.codeLength(page.text, 0);
    text.insert(text.end(), page.text.begin(), page.text.end());
  }
  coder.codeText(text, TextFormat({{text.size(), text::TextKind::kPlain}}));
  auto next = text.begin();
  for (CodePage& page : package.tables) {
    const auto end = next + static_cast<std::ptrdiff_t>(page.text.size());
    std::copy(next, end, page.text.begin());
    next = end;
    if (page.runs.empty()) findRuns(page);
  }
  CodePageCoder pages(coder.symbols(), namesFor(package));
  for (CodePage& page : package.tables) pages.code(page);
}

/// Finds the screenshots that the pictures were made from. This takes a while for each.
void findScreenshots(Package& package) {
  std::vector<GifPicture*> pictures;
  for (Gif& gif : package.gifs) {
    for (GifPicture& picture : gif.pictures) pictures.push_back(&picture);
  }
  std::atomic<std::size_t> next = 0;
  std::vector<std::future<void>> running;
  // Inversion overlaps the longer text stream. Five workers are enough to
  // finish it in that time on a many-core machine.
  const auto workers = std::clamp(std::thread::hardware_concurrency() / 2, 1u, 5u);
  for (unsigned i = 0; i < workers; ++i) {
    running.push_back(std::async(std::launch::async, [&] {
      for (std::size_t j; (j = next++) < pictures.size();) {
        GifPicture& picture = *pictures[j];
        Bytes shades;
        for (const std::uint8_t color : picture.pixels) {
          const std::size_t red = std::size_t{color} * 3;
          shades.push_back(red < picture.colors.size() ? picture.colors[red] : 0);
        }
        picture.screenshot = findScreenshot(shades, picture.width, picture.height);
      }
    }));
  }
  for (std::future<void>& worker : running) worker.get();
}

void codeGifs(StreamCoder& coder, Package& package) {
  FrameCoder frames(coder.symbols());
  ScreenshotCoder screenshots(coder.symbols());
  PictureCoder pictures(coder.symbols());
  for (Gif& gif : package.gifs) {
    frames.code(gif.frame);
    if (gif.pictures.empty()) gif = readGifFrame(gif.frame).value();
    for (GifPicture& picture : gif.pictures) {
      screenshots.code(picture.screenshot, picture.width, picture.height);
      pictures.code(picture);
    }
  }
}

// These do not depend on each other, so they are coded at the same time, each into a stream
// of its own.
struct PartCoder {
  std::function<void(StreamCoder&, Package&)> code;
  std::function<void(Package&)> prepare = {};  // only when compressing
};
const std::vector<PartCoder>& partCoders() {
  static const std::vector<PartCoder> kPartCoders = {
      {[](StreamCoder& coder, Package& package) { coder.codeText(package.text, TextFormat(package.sections)); }},
      {codeTables},
      {codeGifs, findScreenshots},
  };
  return kPartCoders;
}

template <typename CodeStream>
void forEachPart(const CodeStream& codeStream) {
  std::vector<std::future<void>> running;
  for (std::size_t i = 0; i < partCoders().size(); ++i) {
    running.push_back(std::async(std::launch::async, [&codeStream, i] { codeStream(i); }));
  }
  for (std::future<void>& part : running) part.get();
}

void codeStreams(SymbolCoder& coder, std::vector<Bytes>& streams) {
  SizeCoder sizes(coder);
  for (Bytes& stream : streams) sizes.codeLength(stream, 0);
  for (Bytes& stream : streams) {
    for (std::uint8_t& byte : stream) byte = static_cast<std::uint8_t>(coder.codeEvenly(byte, 8));
  }
}

}  // namespace

bool SambaFormat::matches(ByteView input) const { return unpack(input).has_value(); }

void SambaFormat::encode(ByteView input, ArithmeticEncoder& encoder) const {
  Package package = unpack(input).value();
  StreamEncoder coder(encoder);
  codeStart(coder, package);

  std::vector<Bytes> streams(partCoders().size());
  forEachPart([&](std::size_t i) {
    ArithmeticEncoder partEncoder(streams[i]);
    StreamEncoder part(partEncoder);
    if (partCoders()[i].prepare) partCoders()[i].prepare(package);
    partCoders()[i].code(part, package);
    partEncoder.finish();
  });
  codeStreams(coder.symbols(), streams);
}

Bytes SambaFormat::decode(ArithmeticDecoder& decoder, std::size_t size) const {
  Package package;
  StreamDecoder coder(decoder);
  codeStart(coder, package);
  planText(package);

  std::vector<Bytes> streams(partCoders().size());
  codeStreams(coder.symbols(), streams);
  forEachPart([&](std::size_t i) {
    ArithmeticDecoder partDecoder(streams[i]);
    StreamDecoder part(partDecoder);
    partCoders()[i].code(part, package);
  });
  readPdfs(package);
  return packUp(package, size);
}

}  // namespace silpack::samba
