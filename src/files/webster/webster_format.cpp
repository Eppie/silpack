#include "files/webster/webster_format.h"

#include <algorithm>
#include <atomic>
#include <barrier>
#include <cstdint>
#include <exception>
#include <future>
#include <memory>
#include <string_view>
#include <type_traits>
#include <vector>

#include "core/model/blended_predictor.h"
#include "core/symbols/symbol_coder.h"
#include "files/webster/dictionary_model.h"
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

// Code a common prefix just once, then distribute the rest across independently
// coded sections. At fixed boundaries the models can learn from what the other
// sections have already seen. The boundaries and merge order must be the same
// regardless of the order in which the threads run.
template <bool encode>
class Sections {
 public:
  Sections(const WebsterFormat& format, Bytes& text, std::vector<Bytes>& coded)
      : format_(format),
        text_(text),
        coded_(coded),
        count_(coded.size()),
        prefix_(count_ == 1 ? 0 : std::min(kPrefix, text.size() / 8)),
        gate_(static_cast<std::ptrdiff_t>(count_)),
        predictors_(count_),
        dictionaries_(count_),
        spelling_(count_),
        lexical_(count_),
        models_(count_) {}

  void run() {
    std::vector<std::future<void>> jobs;
    jobs.reserve(count_);
    std::promise<void> ready;
    auto start = ready.get_future().share();
    try {
      for (std::size_t i = 0; i < count_; ++i) {
        jobs.emplace_back(std::async(std::launch::async, [this, i, start] {
          start.get();
          try {
            section(i);
            gate_.arrive_and_drop();
          } catch (...) {
            failed_.store(true);
            gate_.arrive_and_drop();
            throw;
          }
        }));
      }
    } catch (...) {
      ready.set_exception(std::current_exception());
      throw;
    }
    ready.set_value();
    for (auto& job : jobs) job.get();
  }

 private:
  using Coder = std::conditional_t<encode, ArithmeticEncoder, ArithmeticDecoder>;

  bool finishedBlock() {
    gate_.arrive_and_wait();
    return !failed_.load();
  }

  void section(std::size_t i) {
    Coder coder(coded_[i]);
    models_[i] = std::make_unique<BlendedPredictor>(format_);
    auto& predictor = *models_[i];
    predictors_[i] = &predictor;
    auto& dictionary = static_cast<DictionaryModel&>(predictor.model());
    dictionaries_[i] = &dictionary;
    spelling_[i] = &dictionary.spelling();
    lexical_[i] = &dictionary.lexical();

    const auto code = [&](std::size_t begin, std::size_t end) {
      for (auto at = begin; at < end; ++at) {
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
      }
    };
    if (count_ == 1) {
      code(0, text_.size());
    } else {
      // Train in parallel, one block behind the first decoder.
      for (std::size_t at = 0; at < prefix_ + kBlock; at += kBlock) {
        if (i == 0) {
          if (at < prefix_) code(at, std::min(prefix_, at + kBlock));
        } else if (at > 0) {
          for (std::size_t j = at - kBlock; j < std::min(prefix_, at); ++j)
            for (int bit = 7; bit >= 0; --bit) predictor.update((text_[j] >> bit) & 1);
        }
        if (!finishedBlock()) return;
      }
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
          // sections in file order. Each imports new words to its own list.
          SequenceNetwork::synchronize(spelling_, i, count_);
          SequenceNetwork::synchronize(lexical_, i, count_);
          for (auto* other : predictors_) other->publish(i, count_);
          for (auto* other : dictionaries_)
            if (other != &dictionary) dictionary.import(*other);
          if (!finishedBlock()) return;
          dictionary.clearAdditions();
        }
        code(first + at, std::min(end, first + at + kBlock));
      }
    }
    if constexpr (encode) coder.finish();
  }

  const WebsterFormat& format_;
  Bytes& text_;
  std::vector<Bytes>& coded_;
  const std::size_t count_;
  const std::size_t prefix_;
  std::barrier<> gate_;
  std::atomic<bool> failed_ = false;
  std::vector<BlendedPredictor*> predictors_;
  std::vector<DictionaryModel*> dictionaries_;
  std::vector<SequenceNetwork*> spelling_, lexical_;
  std::vector<std::unique_ptr<BlendedPredictor>> models_;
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
  Bytes text = removeSyllableMarks(marked);
  SymbolEncoder coder(encoder);
  coder.codeEvenly(static_cast<std::uint32_t>(text.size()), kSizeBits);
  std::vector<Bytes> sections(partsFor(text.size()));
  Sections<true>(*this, text, sections).run();
  for (const auto& section : sections) {
    coder.codeEvenly(static_cast<std::uint32_t>(section.size()), kSizeBits);
    for (auto byte : section) coder.codeEvenly(byte, 8);
  }
  codeSyllableMarks(coder, text, marked);
  codeLineBreaks(coder, joined, input);
}

Bytes WebsterFormat::decode(ArithmeticDecoder& decoder, std::size_t) const {
  SymbolDecoder coder(decoder);
  Bytes text(coder.codeEvenly(0, kSizeBits));
  std::vector<Bytes> sections(partsFor(text.size()));
  for (auto& section : sections) {
    section.resize(coder.codeEvenly(0, kSizeBits));
    for (auto& byte : section) byte = static_cast<std::uint8_t>(coder.codeEvenly(0, 8));
  }
  Sections<false>(*this, text, sections).run();
  return codeLineBreaks(coder, expandMarkup(codeSyllableMarks(coder, text, {})), {});
}

std::unique_ptr<FileModel> WebsterFormat::makeModel(const History& history) const {
  return std::make_unique<DictionaryModel>(history);
}

}  // namespace silpack::webster
