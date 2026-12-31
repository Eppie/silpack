#include "files/ooffice/data_model.h"

#include <array>
#include <optional>

#include "core/hash.h"
#include "core/model/byte_network.h"

namespace silpack::ooffice {
namespace {

using std::uint64_t;

// The input as a series of 32-bit words.
class DataWordState {
 public:
  explicit DataWordState(const History& history) : history_(history) {}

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

using Word = ContextOf<DataWordState>;
using Hash = std::optional<uint64_t>;

template <int age>
Hash lastWord(const DataWordState& s) {
  return hashOf({s.soFar(), s.last(age)});
}

constexpr std::array kWordContexts = {
    Word{"last word", lastWord<1>},
    Word{"word 2", lastWord<2>},
    Word{"word 3", lastWord<3>},
    Word{"word 4", lastWord<4>},
    Word{"pattern of words", [](const DataWordState& s) -> Hash { return hashOf({s.soFar(), s.pattern()}); }},
    Word{"words 1 and 2",
         [](const DataWordState& s) -> Hash { return hashOf({s.soFar(), s.last(1), s.last(2)}); }},
    Word{"words 2 and 4",
         [](const DataWordState& s) -> Hash { return hashOf({s.soFar(), s.last(2), s.last(4)}); }},
    Word{"step of words",
         [](const DataWordState& s) -> Hash { return hashOf({s.soFar(), 2 * s.last(1) - s.last(2)}); }},
    Word{"step of every other word",
         [](const DataWordState& s) -> Hash { return hashOf({s.soFar(), 2 * s.last(2) - s.last(4)}); }},
};

class DataModel final : public FileModel {
 public:
  explicit DataModel(const History& history) : FileModel(history), words_(history) {}

  std::size_t byteForecasts() const override { return 1; }
  std::span<const float> byteForecast(std::size_t) const override { return network_.probabilities(); }
  void next(std::uint8_t byte) override {
    // Use the previous word and its corresponding byte as hints. The
    // alignment and high nibbles help distinguish strings from arrays.
    const auto key = [](uint64_t n) { return static_cast<std::uint32_t>(hashOf({n}) >> 53); };
    const auto last = history_.lastBytes();
    const auto previous = words_.last(1);
    const std::array<std::uint32_t, 10> hints = {
        key(last & 0xFFFF),
        2048 + key(last & 0xFFFFFFFF),
        4096 + key(last & 0xF0F0F0F0F0F0F0F0),
        6144 + key(last & 0xFF00FF00FF00FF),
        8192 + key(previous),
        10240 + key(words_.soFar()),
        12288 + key(words_.pattern()),
        14336 + static_cast<std::uint32_t>((last >> 8) & 255),
        14592 + static_cast<std::uint32_t>((last >> 24) & 255),
        14848 + static_cast<std::uint32_t>(history_.bytes().size() & 15)};
    network_.next(byte, hints);
  }

  std::vector<Context> contexts() const override {
    std::vector<Context> contexts;
    bindContexts<DataWordState>(kWordContexts, words_, contexts);
    // Test a repeated byte within adjacent array entries of several widths.
    for (const std::size_t stride : {2u, 4u, 8u, 12u, 16u, 20u}) {
      const auto item = [this, stride](std::size_t back) -> uint64_t {
        const auto& bytes = history_.bytes();
        return bytes.size() >= back * stride ? bytes[bytes.size() - back * stride] : 256u;
      };
      contexts.push_back({"byte in previous entry", [item] { return hashOf({item(1)}); }});
      contexts.push_back({"bytes in previous entries", [item] { return hashOf({item(1), item(2)}); }});
      contexts.push_back({"byte and previous entry",
                          [item, this] { return hashOf({item(1), history_.lastBytes() & 255}); }});
    }
    return contexts;
  }
  std::vector<MixerContext> firstLayerMixerContexts() const override {
    return {{"pattern of words", 1024,
             [this] { return static_cast<std::size_t>((words_.pattern() >> 4) << 2 | words_.position()); }}};
  }

 private:
  DataWordState words_;
  ByteNetwork network_{
      {.tokenCount = 16384, .hiddenSize = 64, .bpttWindow = 64, .outputLearningRate = 0.03f}};
};

}  // namespace

std::unique_ptr<FileModel> makeDataModel(const History& history) {
  return std::make_unique<DataModel>(history);
}

}  // namespace silpack::ooffice
