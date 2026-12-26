#include "files/ooffice/data_model.h"

#include <array>
#include <optional>

#include "core/hash.h"

namespace silpack::ooffice {
namespace {

using std::uint64_t;

// The input as a series of 32-bit words.
class WordState {
 public:
  explicit WordState(const History& history) : history_(history) {}

  std::size_t position() const { return history_.bytes().size() % 4; }
  /// The bytes of the current word so far.
  uint64_t soFar() const {
    const uint64_t bytes = history_.lastBytes() & ((uint64_t{1} << (8 * position())) - 1);
    return bytes << 2 | position();
  }
  /// A whole word before the current one: 1 is the last.
  std::uint32_t last(std::size_t age) const {
    const Bytes& bytes = history_.bytes();
    const std::size_t end = bytes.size() / 4 * 4;
    if (end < 4 * age) return 0;
    const std::size_t at = end - 4 * age;
    return static_cast<std::uint32_t>(bytes[at] | bytes[at + 1] << 8 | bytes[at + 2] << 16) |
           static_cast<std::uint32_t>(bytes[at + 3]) << 24;
  }
  /// Which of the last few words are small numbers, or zero.
  uint64_t pattern() const {
    uint64_t bits = 0;
    for (std::size_t age = 1; age <= 6; ++age) {
      const std::uint32_t word = last(age);
      bits = bits << 2 | (word == 0 ? 0u : word < 0x10000 ? 1u : word >= 0xFFFF0000 ? 2u : 3u);
    }
    return bits;
  }

 private:
  const History& history_;
};

using Word = ContextOf<WordState>;
using Hash = std::optional<uint64_t>;

template <int age>
Hash lastWord(const WordState& s) {
  return hashOf({s.soFar(), s.last(age)});
}

constexpr std::array kWordContexts = {
    Word{"last word", lastWord<1>},
    Word{"word 2", lastWord<2>},
    Word{"word 3", lastWord<3>},
    Word{"word 4", lastWord<4>},
    Word{"pattern of words", [](const WordState& s) -> Hash { return hashOf({s.soFar(), s.pattern()}); }},
    Word{"words 1 and 2",
         [](const WordState& s) -> Hash { return hashOf({s.soFar(), s.last(1), s.last(2)}); }},
    Word{"words 2 and 4",
         [](const WordState& s) -> Hash { return hashOf({s.soFar(), s.last(2), s.last(4)}); }},
    Word{"step of words",
         [](const WordState& s) -> Hash { return hashOf({s.soFar(), 2 * s.last(1) - s.last(2)}); }},
    Word{"step of every other word",
         [](const WordState& s) -> Hash { return hashOf({s.soFar(), 2 * s.last(2) - s.last(4)}); }},
};

class DataModel final : public FileModel {
 public:
  explicit DataModel(const History& history) : FileModel(history), words_(history) {}

  std::vector<Context> contexts() const override {
    std::vector<Context> contexts;
    bindContexts<WordState>(kWordContexts, words_, contexts);
    return contexts;
  }
  std::vector<Aspect> aspects() const override {
    return {{"pattern of words", 1024,
             [this] { return static_cast<std::size_t>((words_.pattern() >> 4) << 2 | words_.position()); }}};
  }

 private:
  WordState words_;
};

}  // namespace

std::unique_ptr<FileModel> DataFormat::makeModel(const History& history) const {
  return std::make_unique<DataModel>(history);
}

}  // namespace silpack::ooffice
