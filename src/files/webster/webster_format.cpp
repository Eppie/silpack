#include "files/all_formats.h"

#include <algorithm>
#include <atomic>
#include <barrier>
#include <cstdint>
#include <memory>
#include <stdexcept>
#include <string_view>
#include <type_traits>
#include <vector>

#include "core/model/blended_predictor.h"
#include "core/parallel.h"
#include "core/progress.h"
#include "core/symbols/symbol_coder.h"
#include "files/webster/dictionary_model.h"
#include "files/webster/heading_model.h"
#include "files/webster/lexicon.h"
#include "files/webster/line_wrapping.h"
#include "files/webster/markup_codes.h"
#include "files/webster/syllable_marks.h"

namespace silpack::webster {
namespace {

constexpr int kSizeBits = 32;
constexpr std::size_t kMaxParts = 9;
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
  Bytes spelling;
  std::vector<Cursor> starts;
};

Headings codeHeadings(SymbolCoder& coder, std::size_t size, ByteView input) {
  Headings result;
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
  if (length > size) throw std::invalid_argument("too many headword bytes");
  result.spelling.resize(length);
  // A section can begin partway through a spelling. Its offset and one bit
  // suffice to find the next byte without waiting for another section.
  for (std::size_t i = 1; i < count; ++i) {
    auto& start = result.starts[i];
    start.offset = coder.codeEvenly(static_cast<std::uint32_t>(start.offset), kSizeBits);
    start.inside = coder.codeEvenly(start.inside, 1) != 0;
    if (start.offset > length || start.offset < result.starts[i - 1].offset)
      throw std::runtime_error("invalid headword offset");
  }
  if (!length) return result;
  progress::Stream progress(length, std::size_t{0});
  BlendedPredictor predictor{makeModel<HeadingModel>};
  bool begin = true;
  for (auto& byte : result.spelling) {
    if (begin) {
      for (int bit = 7; bit >= 0; --bit) predictor.update((openingTag(Element::kHeadword) >> bit) & 1);
    }
    std::uint8_t value = 0;
    for (int bit = 7; bit >= 0; --bit) {
      const int coded = coder.codeBit((byte >> bit) & 1, predictor.p1());
      predictor.update(coded);
      value = static_cast<std::uint8_t>(value * 2 + coded);
    }
    byte = value;
    begin = byte == closingTag(Element::kHeadword);
    progress.advance();
  }
  return result;
}

// Code a common prefix just once, then distribute the rest across independently
// coded sections. At fixed boundaries the models can learn from what the other
// sections have already seen. The boundaries and merge order must be the same
// regardless of the order in which the threads run.
template <bool encode>
class Sections {
 public:
  Sections(Bytes& text, std::vector<Bytes>& coded, const Headings& headings, progress::Stream& progress)
      : text_(text),
        coded_(coded),
        headings_(headings),
        lexicon_(headings.spelling),
        count_(coded.size()),
        prefix_(prefixFor(text.size(), count_)),
        gate_(static_cast<std::ptrdiff_t>(count_)),
        predictors_(count_),
        dictionaries_(count_),
        spelling_(count_),
        lexical_(count_),
        models_(count_),
        progress_(progress) {}

  void run() {
    runTogether(count_, [this](std::size_t i) {
      try {
        section(i);
      } catch (...) {
        failed_.store(true);
        // Only the leader publishes the decoded prefix. Wake its readers
        // as well as any workers waiting at the next block boundary.
        if (!i) publishPrefix(prefix_);
        gate_.arrive_and_drop();
        throw;
      }
      gate_.arrive_and_drop();
    });
  }

 private:
  using Coder = std::conditional_t<encode, ArithmeticEncoder, ArithmeticDecoder>;

  bool finishedBlock() {
    gate_.arrive_and_wait();
    return !failed_.load();
  }

  void publishPrefix(std::size_t end) {
    if constexpr (!encode) {
      prefixReady_.store(end);
      prefixReady_.notify_all();
    }
  }

  void section(std::size_t i) {
    Coder coder(coded_[i]);
    models_[i] = std::make_unique<BlendedPredictor>(makeModel<DictionaryModel>);
    auto& predictor = *models_[i];
    predictors_[i] = &predictor;
    auto& dictionary = static_cast<DictionaryModel&>(predictor.model());
    dictionary.use(lexicon_);
    dictionaries_[i] = &dictionary;
    spelling_[i] = &dictionary.spelling();
    lexical_[i] = &dictionary.lexical();

    auto cursor = headings_.starts[i];
    const auto code = [&](std::size_t begin, std::size_t end) {
      for (auto at = begin; at < end; ++at) {
        // Train on a headword in its original position, even though its
        // contents have already been transmitted.
        if (cursor.inside) {
          if (cursor.offset >= headings_.spelling.size()) throw std::invalid_argument("missing headword");
          const auto byte = headings_.spelling[cursor.offset];
          if constexpr (!encode) text_[at] = byte;
          for (int bit = 7; bit >= 0; --bit) predictor.update((byte >> bit) & 1);
          cursor.accept(byte);
          continue;
        }
        std::uint8_t byte = 0;
        for (int bit = 7; bit >= 0; --bit) {
          int value;
          if constexpr (encode) {
            value = (text_[at] >> bit) & 1;
            coder.encode(value, predictor.p1());
          } else {
            value = coder.decode(predictor.p1());
            byte = static_cast<std::uint8_t>(byte * 2 + value);
          }
          predictor.update(value);
        }
        if constexpr (!encode) text_[at] = byte;
        cursor.accept(text_[at]);
      }
    };
    if (count_ == 1) {
      for (std::size_t at = 0; at < text_.size(); at += kBlock) {
        const auto end = std::min(text_.size(), at + kBlock);
        code(at, end);
        progress_.advance(end - at);
      }
    } else {
      // No statistics are shared while the workers train on the common
      // prefix. Let each train at its own pace. During decoding only the
      // leader writes the text, and readers wait for complete blocks.
      if (i == 0) {
        for (std::size_t at = 0; at < prefix_; at += kBlock) {
          const auto end = std::min(prefix_, at + kBlock);
          code(at, end);
          progress_.advance(end - at);
          publishPrefix(end);
        }
      } else {
        for (std::size_t at = 0; at < prefix_;) {
          std::size_t end = prefix_;
          if constexpr (!encode) {
            end = prefixReady_.load();
            if (end == at) {
              prefixReady_.wait(at);
              continue;
            }
            if (failed_.load()) return;
          }
          for (; at < end; ++at)
            for (int bit = 7; bit >= 0; --bit) predictor.update((text_[at] >> bit) & 1);
        }
      }
      if (!finishedBlock()) return;
      dictionary.clearAdditions();
      if (!i) BlendedPredictor::share(predictors_);
      if (!finishedBlock()) return;

      dictionary.spelling().prepareSharing();
      dictionary.lexical().prepareSharing(dictionary.lexical().itemCount());
      const auto remaining = text_.size() - prefix_;
      const auto first = prefix_ + remaining * i / count_;
      const auto end = prefix_ + remaining * (i + 1) / count_;
      const auto longest = (remaining + count_ - 1) / count_;
      for (std::size_t at = 0; at < longest; at += kBlock) {
        if (at) {
          if (!finishedBlock()) return;
          // Each worker publishes a disjoint set of contexts, visiting the
          // sections in file order. Each imports associations learned elsewhere.
          SequenceNetwork::synchronize(spelling_, i, count_);
          SequenceNetwork::synchronize(lexical_, i, count_);
          for (auto* other : predictors_) other->publish(i, count_);
          for (auto* other : dictionaries_)
            if (other != &dictionary) dictionary.import(*other);
          if (!finishedBlock()) return;
          dictionary.clearAdditions();
        }
        const auto stop = std::min(end, first + at + kBlock);
        code(first + at, stop);
        // The workers keep in step, so the first one can count for all of them.
        if (i == 0 && first + at < stop) progress_.advance(stop - first - at, (stop - first - at) * count_);
      }
    }
    coder.finish();
  }

  Bytes& text_;
  std::vector<Bytes>& coded_;
  const Headings& headings_;
  const Lexicon lexicon_;
  const std::size_t count_;
  const std::size_t prefix_;
  std::barrier<> gate_;
  std::atomic<bool> failed_ = false;
  std::atomic<std::size_t> prefixReady_ = 0;
  std::vector<BlendedPredictor*> predictors_;
  std::vector<DictionaryModel*> dictionaries_;
  std::vector<SequenceNetwork*> spelling_, lexical_;
  std::vector<std::unique_ptr<BlendedPredictor>> models_;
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
  Bytes text = removeSyllableMarks(marked);
  SymbolEncoder coder(encoder);
  coder.codeEvenly(static_cast<std::uint32_t>(text.size()), kSizeBits);
  std::vector<Bytes> sections(partsFor(text.size()));
  progress::Stream progress(leaderWork(text.size()), text.size());
  const auto headings = codeHeadings(coder, text.size(), text);
  Sections<true>(text, sections, headings, progress).run();
  for (const auto& section : sections) coder.writeStream(section);
  codeSyllableMarks(coder, text, marked);
  codeLineBreaks(coder, joined, input);
  return true;
}

Bytes decode(ArithmeticDecoder& decoder, std::size_t size) {
  SymbolDecoder coder(decoder);
  const auto length = decoder.checkedSize(coder.codeEvenly(0, kSizeBits));
  // A literal can acquire at most one escape during line joining or markup coding.
  if ((length + 1) / 2 > size) throw std::runtime_error("invalid Webster text size");
  Bytes text(length);
  std::vector<Bytes> sections(partsFor(text.size()));
  progress::Stream progress(leaderWork(text.size()), text.size());
  const auto headings = codeHeadings(coder, text.size(), {});
  for (auto& section : sections) section = coder.readStream();
  Sections<false>(text, sections, headings, progress).run();
  return codeLineBreaks(coder, expandMarkup(codeSyllableMarks(coder, text, {})), {});
}

}  // namespace

// The Silesia file `webster`: Webster's Unabridged Dictionary of 1913, from Project Gutenberg.
const FileFormat kFormat{tryEncode, decode};

}  // namespace silpack::webster
