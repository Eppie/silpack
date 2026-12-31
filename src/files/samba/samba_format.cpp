#include "files/all_formats.h"

#include <algorithm>
#include <functional>
#include <limits>
#include <memory>
#include <mutex>
#include <span>
#include <stdexcept>
#include <thread>
#include <type_traits>
#include <utility>
#include <vector>

#include "core/coding/byte_stream.h"
#include "core/input/tar.h"
#include "core/model/blended_predictor.h"
#include "core/parallel.h"
#include "core/progress.h"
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
#include "files/samba/token_correction.h"

namespace silpack::samba {
namespace {

ModelFactory textModel(std::vector<text::Section> sections) {
  return [sections = std::move(sections)](const History& history) {
    return std::make_unique<TextModel>(history, sections);
  };
}

using Sections = std::span<const text::Section>;

// The main text stream keeps the usual predictor intact. Train the extra
// correction separately on its final probabilities in both directions.
template <typename Coder>
void codeMainText(Bytes& bytes, const ModelFactory& model, Sections sections, Coder& coder) {
  constexpr bool kReading = std::is_same_v<Coder, ArithmeticDecoder>;
  if constexpr (kReading) coder.checkedSize(bytes.size());
  progress::Stream progress(bytes.size());
  BlendedPredictor predictor(model);
  TokenCorrection correction;
  std::size_t at = 0;
  for (const auto& section : sections) {
    if (section.end < at || section.end > bytes.size()) throw std::runtime_error("bad Samba text section");
    correction.beginFile(at);
    while (at < section.end) {
      correction.beginByte(ByteView(bytes).first(at));
      int value = 0;
      for (int shift = 7; shift >= 0; --shift) {
        const auto probability = correction.predict(predictor.p1());
        int bit;
        if constexpr (kReading) {
          bit = coder.decode(probability);
          value = (value << 1) | bit;
        } else {
          bit = (bytes[at] >> shift) & 1;
          coder.encode(bit, probability);
        }
        predictor.update(bit);
        correction.learn(bit);
      }
      if constexpr (kReading) bytes[at] = static_cast<std::uint8_t>(value);
      correction.endByte(ByteView(bytes).first(++at));
      progress.advance();
    }
  }
  if (at != bytes.size()) throw std::runtime_error("incomplete Samba text sections");
}

// Codes symbols and text into one stream, in either direction.
class StreamCoder {
 public:
  virtual ~StreamCoder() = default;
  virtual SymbolCoder& symbols() = 0;
  /// The text must have the right size.
  virtual void codeText(Bytes& text, const ModelFactory& model, Sections sections = {}) = 0;
};

class StreamEncoder final : public StreamCoder {
 public:
  explicit StreamEncoder(ArithmeticEncoder& encoder) : encoder_(encoder), symbols_(encoder) {}
  SymbolCoder& symbols() override { return symbols_; }
  void codeText(Bytes& text, const ModelFactory& model, Sections sections) override {
    if (sections.empty())
      encodeBytes(text, encoder_, model);
    else
      codeMainText(text, model, sections, encoder_);
  }

 private:
  ArithmeticEncoder& encoder_;
  SymbolEncoder symbols_;
};

class StreamDecoder final : public StreamCoder {
 public:
  explicit StreamDecoder(ArithmeticDecoder& decoder) : decoder_(decoder), symbols_(decoder) {}
  SymbolCoder& symbols() override { return symbols_; }
  void codeText(Bytes& text, const ModelFactory& model, Sections sections) override {
    if (sections.empty())
      text = decodeBytes(decoder_, text.size(), model);
    else
      codeMainText(text, model, sections, decoder_);
  }

 private:
  ArithmeticDecoder& decoder_;
  SymbolDecoder symbols_;
};

class SizeCoder {
 public:
  SizeCoder(SymbolCoder& coder, std::size_t budget) : coder_(coder), remaining_(budget) {}

  template <typename Number>
  void code(Number& size, std::uint64_t context1, std::uint64_t context2 = 0) {
    const auto result = model_.code(coder_, static_cast<std::int64_t>(size), context1, context2);
    if (!std::in_range<Number>(result)) throw std::runtime_error("invalid Samba size");
    size = static_cast<Number>(result);
  }
  template <typename List>
  void codeLength(List& list, std::uint64_t context1, std::uint64_t context2 = 0,
                  std::size_t maxCount = std::numeric_limits<std::size_t>::max()) {
    constexpr auto width = sizeof(typename List::value_type);
    const auto limit = std::min(maxCount, remaining_ / width);
    const auto size = model_.codeBounded(coder_, list.size(), limit, context1, context2);
    remaining_ -= size * width;
    list.resize(size);
  }

 private:
  SymbolCoder& coder_;
  NumberModel model_;
  std::size_t remaining_;
};

// The parts of the package. What is not known yet when decompressing is empty, or has the
// right size and is filled in.

/// The headers, and the sizes that planText() needs.
void codeStart(StreamCoder& coder, Package& package, std::size_t tarSize) {
  HeaderList list = splitHeaders(package.headers);
  SizeCoder sizes(coder.symbols(), coder.symbols().limit());
  sizes.codeLength(list.first, 0, 0, kTarBlock);
  if (list.first.size() != kTarBlock) throw std::runtime_error("bad Samba tar header size");
  sizes.codeLength(list.names, 0, 0, tarSize);
  sizes.codeLength(list.numbers, 0, 0, tarSize / kTarBlock);
  const auto format = textModel({{list.first.size() + list.names.size(), text::TextKind::kPlain}});
  coder.codeText(list.first, format);
  coder.codeText(list.names, format);
  codeNumbers(coder.symbols(), list);
  package.headers = joinHeaders(list);

  sizes.codeLength(package.rewrittenSizes, 6, 0, list.numbers.size());
  for (auto& size : package.rewrittenSizes) sizes.code(size, 7);
  sizes.codeLength(package.pdfs, 1, 0, list.numbers.size());
  for (Pdf& pdf : package.pdfs) {
    sizes.codeLength(pdf.frame, 2);
    sizes.codeLength(pdf.streams, 3);
    int level = 0;
    for (PdfStream& stream : pdf.streams) {
      sizes.code(stream.level, 4, static_cast<unsigned>(level));
      if (stream.level != 1 && stream.level != 6) throw std::runtime_error("bad Samba PDF level");
      level = stream.level;
      sizes.codeLength(stream.content, 5, static_cast<unsigned>(level));
    }
  }
}

void codeTables(StreamCoder& coder, Package& package) {
  SizeCoder sizes(coder.symbols(), coder.symbols().limit());
  Bytes text;
  for (CodePage& page : package.tables) {
    sizes.codeLength(page.text, 0);
    text.insert(text.end(), page.text.begin(), page.text.end());
  }
  coder.codeText(text, textModel({{text.size(), text::TextKind::kPlain}}));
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
  // This overlaps the longer text stream, and leaves processors for the team that codes it.
  const auto workers = std::clamp(std::thread::hardware_concurrency() / 2, 1u, 8u);
  progress::Stream stage(pictures.size(), "matching screenshots");
  std::mutex mutex;
  parallelFor(
      pictures.size(),
      [&](std::size_t i) {
        GifPicture& picture = *pictures[i];
        Bytes shades;
        for (const std::uint8_t color : picture.pixels) {
          const std::size_t red = std::size_t{color} * 3;
          shades.push_back(red < picture.colors.size() ? picture.colors[red] : 0);
        }
        picture.screenshot = findScreenshot(shades, picture.width, picture.height);
        const std::lock_guard lock(mutex);
        stage.advance();
      },
      workers);
}

void codeGifs(StreamCoder& coder, Package& package) {
  FrameCoder frames(coder.symbols());
  ScreenshotCoder screenshots(coder.symbols());
  PictureCoder pictures(coder.symbols());
  for (Gif& gif : package.gifs) {
    frames.code(gif.frame);
    if (gif.pictures.empty()) {
      auto decoded = readGifFrame(gif.frame);
      if (!decoded || decoded->frame.size() != gif.frame.size()) throw std::runtime_error("bad Samba GIF frame");
      gif = std::move(*decoded);
    }
    for (GifPicture& picture : gif.pictures) {
      if (!picture.height || !picture.width || picture.width > coder.symbols().limit() / picture.height)
        throw std::runtime_error("bad Samba GIF dimensions");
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
      {[](StreamCoder& coder, Package& package) {
        coder.codeText(package.text, textModel(package.sections), package.sections);
      }},
      {codeTables},
      {codeGifs, findScreenshots},
  };
  return kPartCoders;
}

void codeStreams(SymbolCoder& coder, std::vector<Bytes>& streams, std::size_t budget) {
  SizeCoder sizes(coder, budget);
  for (Bytes& stream : streams) sizes.codeLength(stream, 0);
  for (Bytes& stream : streams) {
    for (std::uint8_t& byte : stream) byte = static_cast<std::uint8_t>(coder.codeEvenly(byte, 8));
    progress::addCoded(-static_cast<std::int64_t>(stream.size()));
  }
}

bool tryEncode(ByteView input, ArithmeticEncoder& encoder) {
  auto parsed = unpack(input);
  if (!parsed) return false;
  Package& package = *parsed;
  StreamEncoder coder(encoder);
  codeStart(coder, package, input.size());

  std::vector<Bytes> streams(partCoders().size());
  parallelFor(streams.size(), [&](std::size_t i) {
    ArithmeticEncoder partEncoder(streams[i]);
    StreamEncoder part(partEncoder);
    if (partCoders()[i].prepare) partCoders()[i].prepare(package);
    partCoders()[i].code(part, package);
    partEncoder.finish();
  });
  codeStreams(coder.symbols(), streams, coder.symbols().limit());
  return true;
}

Bytes decode(ArithmeticDecoder& decoder, std::size_t size) {
  Package package;
  StreamDecoder coder(decoder);
  codeStart(coder, package, size);
  planText(package, size, decoder.limit());

  std::vector<Bytes> streams(partCoders().size());
  codeStreams(coder.symbols(), streams, std::min(decoder.unread() + 8, decoder.limit()));
  decoder.finish();
  parallelFor(streams.size(), [&](std::size_t i) {
    ArithmeticDecoder partDecoder(streams[i], decoder.limit());
    StreamDecoder part(partDecoder);
    partCoders()[i].code(part, package);
    partDecoder.finish();
  });
  readPdfs(package);
  return packUp(package, size);
}

}  // namespace

// The Silesia file `samba`: a tar with the source code of Samba 2.2.3a and its manuals.
const FileFormat kFormat{tryEncode, decode};

}  // namespace silpack::samba
