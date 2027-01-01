#include "files/all_formats.h"

#include <algorithm>
#include <atomic>
#include <barrier>
#include <cstdint>
#include <memory>
#include <numeric>
#include <stdexcept>
#include <string_view>
#include <type_traits>

#include "core/array.h"
#include "core/fail.h"
#include "core/model/context_mixing_predictor.h"
#include "core/parallel.h"
#include "core/progress.h"
#include "core/symbols/symbol_coder.h"
#include "core/text/token_correction.h"
#include "files/webster/dictionary_model.h"
#include "files/webster/heading_model.h"
#include "files/webster/lexicon.h"
#include "files/webster/line_wrapping.h"
#include "files/webster/markup_codes.h"
#include "files/webster/structure_correction.h"
#include "files/webster/syllable_marks.h"

namespace silpack::webster {
namespace {

constexpr int kSizeBits = 32;
constexpr std::size_t kMaxParts = 6;
constexpr std::size_t kBlock = 8192;
constexpr std::size_t kPrefix = 2350000;

std::size_t partsFor(std::size_t size) { return std::min(kMaxParts, 1 + size / 640000); }

std::size_t prefixFor(std::size_t size, std::size_t parts) {
  return parts == 1 ? 0 : std::min(kPrefix, size / 8);
}

/// How many bytes the first worker goes through: the prefix, then its own section.
std::size_t leaderWork(std::size_t size) {
  const auto parts = partsFor(size);
  const auto prefix = prefixFor(size, parts);
  return prefix + (size - prefix) / parts;
}

// Leave each opening tag in the text, and code the spelling and closing tag
// separately. That makes every headword available before the definitions,
// including references to words that come later in alphabetical order.
struct Headings {
  struct Cursor {
    std::size_t offset = 0;
    bool inside = false;
    void accept(std::uint8_t byte) {
      if (inside) ++offset;
      if (byte == openingTag(Element::kHeadword)) inside = true;
      if (byte == closingTag(Element::kHeadword)) inside = false;
    }
  };
  CommonWords common;
  Bytes spelling;
  Array<Cursor> starts;
};

Headings codeHeadings(SymbolCoder& coder, std::size_t size, ByteView input, const CommonWords& common) {
  Headings result;
  result.common = common;
  const auto count = partsFor(size);
  const auto prefix = prefixFor(size, count);
  result.starts.resize(count);
  Headings::Cursor cursor;
  std::size_t section = 1;
  for (std::size_t i = 0; i < input.size(); ++i) {
    if (section < count && i == prefix + (size - prefix) * section / count) {
      result.starts[section++] = cursor;
    }
    if (cursor.inside) result.spelling.push_back(input[i]);
    cursor.accept(input[i]);
  }
  const auto length = coder.codeEvenly(static_cast<std::uint32_t>(result.spelling.size()), kSizeBits);
  if (length > size) fail<std::invalid_argument>("too many headword bytes");
  result.spelling.resize(length);
  // A section can begin partway through a spelling. Its offset and one bit
  // suffice to find the next byte without waiting for another section.
  for (std::size_t i = 1; i < count; ++i) {
    auto& start = result.starts[i];
    start.offset = coder.codeEvenly(static_cast<std::uint32_t>(start.offset), kSizeBits);
    start.inside = coder.codeEvenly(start.inside, 1) != 0;
    if (start.offset > length || start.offset < result.starts[i - 1].offset)
      fail("invalid headword offset");
  }
  if (!length) return result;
  progress::Stream progress(length, std::size_t{0});
  ContextMixingPredictor predictor{makeModel<HeadingModel>};
  const auto& model = static_cast<const HeadingModel&>(predictor.model());
  HeadingOrder order;
  bool begin = true;
  for (auto& byte : result.spelling) {
    if (begin) {
      for (int bit = 7; bit >= 0; --bit) predictor.update((openingTag(Element::kHeadword) >> bit) & 1);
    }
    model.prepare(order);
    unsigned partial = 1;
    for (int bit = 7; bit >= 0; --bit) {
      const auto probability = order.predict(predictor.p1(), partial, static_cast<unsigned>(7 - bit));
      const int coded = coder.codeBit((byte >> bit) & 1, probability);
      predictor.update(coded);
      order.learn(coded);
      partial = partial * 2 + static_cast<unsigned>(coded);
    }
    byte = static_cast<std::uint8_t>(partial);
    order.end(byte);
    begin = byte == closingTag(Element::kHeadword);
    progress.advance();
  }
  return result;
}

// The first section begins with a common prefix. Its model learns that with the help of all
// processors, and the others continue from a copy. Then they are coded at the same time. At fixed
// boundaries the models can learn from what the other sections have already seen. The boundaries
// and merge order must be the same regardless of the order in which the threads run.
template <bool encode>
class Sections {
 public:
  Sections(Bytes& text, Array<Bytes>& coded, const Headings& headings, progress::Stream& progress)
      : text_(text),
        coded_(coded),
        headings_(headings),
        lexicon_(headings.spelling),
        count_(coded.size()),
        prefix_(prefixFor(text.size(), count_)),
        gate_(static_cast<std::ptrdiff_t>(count_)),
        sections_(count_),
        predictors_(count_),
        spelling_(count_),
        lexical_(count_),
        progress_(progress) {}

  void run() {
    create(0);
    const auto alone = count_ == 1 ? text_.size() : prefix_;
    for (std::size_t at = 0; at < alone; at += kBlock) {
      const auto end = std::min(alone, at + kBlock);
      sections_[0]->code(*this, at, end);
      progress_.advance(end - at);
    }
    if (count_ > 1) {
      runTogether(count_, [this](std::size_t i) {
#if defined(__cpp_exceptions)
        try {
#endif
          codeRest(i);
#if defined(__cpp_exceptions)
        } catch (...) {
          failed_.store(true);
          gate_.arrive_and_drop();
          throw;
        }
#endif
        gate_.arrive_and_drop();
      });
    }
    for (auto& section : sections_) section->coder.finish();
  }

 private:
  using Coder = std::conditional_t<encode, ArithmeticEncoder, ArithmeticDecoder>;

  struct Section {
    Section(Bytes& coded, const Lexicon& lexicon, const CommonWords& common, Headings::Cursor start,
            std::size_t first)
        : coder(coded),
          predictor(makeModel<DictionaryModel>),
          dictionary(static_cast<DictionaryModel&>(predictor.model())),
          cursor(start),
          origin(first) {
      correction.beginFile(0);
      dictionary.use(lexicon, common);
    }

    void code(Sections& all, std::size_t begin, std::size_t end) {
      const Bytes& spelling = all.headings_.spelling;
      // Only this worker's decoded bytes are available to its correction.
      // Keep its history across blocks, including the leader's prefix.
      const ByteView local = ByteView(all.text_).subspan(origin, end - origin);
      for (auto at = begin; at < end; ++at) {
        correction.beginByte(local.first(at - origin));
        // The separately coded headwords train both predictors for free.
        const bool supplied = cursor.inside;
        if (supplied && cursor.offset >= spelling.size()) fail<std::invalid_argument>("missing headword");
        std::uint8_t byte = 0;
        for (int bit = 7; bit >= 0; --bit) {
          const BitProbability32 base = predictor.p1();
          const auto token = std::midpoint(base, correction.predict(base));
          const auto p = supplied ? token : structure.predict(token);
          int value;
          if (supplied) {
            value = (spelling[cursor.offset] >> bit) & 1;
          } else if constexpr (encode) {
            value = (all.text_[at] >> bit) & 1;
            coder.encode(value, p);
          } else {
            value = coder.decode(p);
          }
          predictor.update(value);
          correction.learn(value);
          if (!supplied) structure.learn(value);
          if constexpr (!encode) byte = static_cast<std::uint8_t>(byte * 2 + value);
        }
        if constexpr (!encode) all.text_[at] = byte;
        correction.endByte(local.first(at - origin + 1));
        structure.endByte(all.text_[at]);
        cursor.accept(all.text_[at]);
      }
    }

    Coder coder;
    ContextMixingPredictor predictor;
    DictionaryModel& dictionary;
    Headings::Cursor cursor;
    const std::size_t origin;
    text::TokenCorrection correction;
    StructureCorrection structure;
  };

  void create(std::size_t i) {
    const auto origin = i == 0 ? 0 : prefix_ + (text_.size() - prefix_) * i / count_;
    sections_[i] =
        std::make_unique<Section>(coded_[i], lexicon_, headings_.common, headings_.starts[i], origin);
    predictors_[i] = &sections_[i]->predictor;
    spelling_[i] = &sections_[i]->dictionary.spelling();
    lexical_[i] = &sections_[i]->dictionary.lexical();
  }

  bool finishedBlock() {
    gate_.arrive_and_wait();
    return !failed_.load();
  }

  void codeRest(std::size_t i) {
    if (i > 0) create(i);
    if (!finishedBlock()) return;
    if (i == 0) ContextMixingPredictor::share(predictors_);
    if (!finishedBlock()) return;
    Section& section = *sections_[i];
    DictionaryModel& dictionary = section.dictionary;
    if (i > 0) {
      dictionary.continueFrom(sections_[0]->dictionary);
      section.predictor.continueFrom(sections_[0]->predictor);
      section.structure.continueFrom(sections_[0]->structure);
    }
    if (!finishedBlock()) return;

    dictionary.beginBlock();
    dictionary.spelling().prepareSharing();
    const auto remaining = text_.size() - prefix_;
    const auto first = prefix_ + remaining * i / count_;
    const auto end = prefix_ + remaining * (i + 1) / count_;
    const auto longest = (remaining + count_ - 1) / count_;
    for (std::size_t at = 0; at < longest; at += kBlock) {
      if (at) {
        if (!finishedBlock()) return;
        // Each worker publishes a disjoint set of contexts, visiting the
        // sections in file order. Each imports associations learned elsewhere.
        GruPredictor::averageParameters(spelling_, i, count_);
        GruPredictor::averageParameters(lexical_, i, count_);
        for (auto* other : predictors_) other->publish(i, count_);
        for (const auto& other : sections_) dictionary.import(other->dictionary);
        if (!finishedBlock()) return;
        dictionary.beginBlock();
      }
      const auto stop = std::min(end, first + at + kBlock);
      section.code(*this, first + at, stop);
      // The workers keep in step, so the first one can count for all of them.
      if (i == 0 && first + at < stop) progress_.advance(stop - first - at, (stop - first - at) * count_);
    }
  }

  Bytes& text_;
  Array<Bytes>& coded_;
  const Headings& headings_;
  const Lexicon lexicon_;
  const std::size_t count_;
  const std::size_t prefix_;
  std::barrier<> gate_;
  std::atomic<bool> failed_ = false;
  Array<std::unique_ptr<Section>> sections_;
  Array<ContextMixingPredictor*> predictors_;
  Array<GruPredictor*> spelling_, lexical_;
  progress::Stream& progress_;
};

bool matches(ByteView input) {
  constexpr std::string_view kTitle = "1913 Webster Unabridged Dictionary";
  const std::string_view start(reinterpret_cast<const char*>(input.data()),
                               std::min<std::size_t>(input.size(), 200));
  return start.find(kTitle) != std::string_view::npos && input.size() < (std::uint64_t{1} << (kSizeBits - 1));
}

bool tryEncode(ByteView input, ArithmeticEncoder& encoder) {
  if (!matches(input)) return false;
  const Bytes joined = joinLines(input);
  const Bytes marked = shortenMarkup(joined);
  const Bytes plain = removeSyllableMarks(marked);
  CommonWords common;
  Bytes text = common.shorten(plain);
  SymbolEncoder coder(encoder);
  coder.codeEvenly(static_cast<std::uint32_t>(text.size()), kSizeBits);
  common.code(coder);
  Array<Bytes> sections(partsFor(text.size()));
  progress::Stream progress(leaderWork(text.size()), text.size());
  const auto headings = codeHeadings(coder, text.size(), text, common);
  Sections<true>(text, sections, headings, progress).run();
  for (const auto& section : sections) coder.writeStream(section);
  codeSyllableMarks(coder, plain, marked);
  codeLineBreaks(coder, joined, input);
  return true;
}

Bytes decode(ArithmeticDecoder& decoder, std::size_t size) {
  SymbolDecoder coder(decoder);
  const auto length = decoder.checkedSize(coder.codeEvenly(0, kSizeBits));
  // A literal can acquire at most one escape during line joining or markup coding.
  if ((length + 1) / 2 > size) fail("invalid Webster text size");
  CommonWords common;
  common.code(coder);
  Bytes text(length);
  Array<Bytes> sections(partsFor(text.size()));
  progress::Stream progress(leaderWork(text.size()), text.size());
  const auto headings = codeHeadings(coder, text.size(), {}, common);
  for (auto& section : sections) section = coder.readStream();
  Sections<false>(text, sections, headings, progress).run();
  return codeLineBreaks(coder, expandMarkup(codeSyllableMarks(coder, common.restore(text, size), {})), {});
}

}  // namespace

// The Silesia file `webster`: Webster's Unabridged Dictionary of 1913, from Project Gutenberg.
const FileFormat kFormat{tryEncode, decode};

}  // namespace silpack::webster
