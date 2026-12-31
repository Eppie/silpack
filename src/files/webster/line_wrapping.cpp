#include "files/webster/line_wrapping.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <string_view>

#include "core/model/adaptive_bit_probability.h"

namespace silpack::webster {
namespace {

constexpr std::string_view kLineBreak = "\r\n";
constexpr std::string_view kEmptyLine = "\r\n\r\n";
constexpr std::uint8_t kEscape = 0x01;  // before a byte that would mean something else here

std::string_view asText(ByteView bytes) {
  return {reinterpret_cast<const char*>(bytes.data()), bytes.size()};
}

void append(Bytes& bytes, std::string_view text) { bytes.insert(bytes.end(), text.begin(), text.end()); }

// Predicts line breaks. Finds out by itself how wide the lines are, which changes a few times.
class BreakModel {
 public:
  /// `end` is where the next word would end on the current line.
  float probability(std::size_t end, std::size_t kind) {
    end_ = end;
    const auto best = std::min_element(errors_.begin(), errors_.end());
    const auto width = kMinWidth + static_cast<std::size_t>(best - errors_.begin());
    const std::size_t excess = std::clamp(end + kFar, width, width + 2 * kFar) - width;
    const std::size_t doubt = *best < 0.05f ? 0 : *best < 0.5f ? 1 : *best < 1.5f ? 2 : 3;
    probability_ = &probabilities_[(excess * 4 + doubt) * 8 + kind];
    return probability_->p1();
  }

  void update(int bit) {
    probability_->update(bit);
    for (std::size_t i = 0; i < kWidths; ++i) {
      const bool isRight = (end_ > kMinWidth + i) == (bit == 1);
      errors_[i] = errors_[i] * kFade + (isRight ? 0.0f : 1.0f);
    }
  }

 private:
  static constexpr std::size_t kMinWidth = 60;
  static constexpr std::size_t kWidths = 20;
  static constexpr std::size_t kFar = 8;
  static constexpr float kFade = 0.99f;

  std::array<float, kWidths> errors_{};  // recent wrong predictions of each width
  std::array<AdaptiveBitProbability, (2 * kFar + 1) * 4 * 8> probabilities_{};
  AdaptiveBitProbability* probability_ = nullptr;
  std::size_t end_ = 0;
};

}  // namespace

Bytes joinLines(ByteView text) {
  Bytes joined;
  joined.reserve(text.size());
  std::string_view rest = asText(text);
  while (!rest.empty()) {
    if (rest.starts_with(kEmptyLine)) {
      joined.push_back('\n');
      rest.remove_prefix(kEmptyLine.size());
    } else if (rest.starts_with(kLineBreak)) {
      joined.push_back(' ');
      rest.remove_prefix(kLineBreak.size());
    } else {
      const auto byte = static_cast<std::uint8_t>(rest.front());
      if (byte == '\n' || byte == kEscape) joined.push_back(kEscape);
      joined.push_back(byte);
      rest.remove_prefix(1);
    }
  }
  return joined;
}

Bytes codeLineBreaks(SymbolCoder& coder, ByteView joined, ByteView original) {
  constexpr std::string_view kForcedBreak = "<BR>";
  Bytes text;
  text.reserve(original.empty() ? joined.size() + joined.size() / 16 : original.size());
  BreakModel model;
  std::size_t lineStart = 0;
  for (std::size_t i = 0; i < joined.size(); ++i) {
    const std::uint8_t byte = joined[i];
    if (byte == '\n') {
      append(text, kEmptyLine);
      lineStart = text.size();
    } else if (byte == ' ') {
      std::size_t next = i + 1;
      while (next < joined.size() && joined[next] != ' ' && joined[next] != '\n') ++next;
      const auto following = asText(joined.subspan(i + 1));
      const std::size_t kind = asText(text).ends_with(kForcedBreak)                             ? 1
                               : following.starts_with("</p>")                                  ? 2
                               : following.starts_with(' ')                                     ? 3
                               : text.size() == lineStart || text.back() == ' '                 ? 4
                               : following.starts_with("<b>") && asText(text).ends_with("</b>") ? 5
                               : following.starts_with("<row>")                                 ? 6
                               : following.starts_with("<hw>")                                  ? 7
                                                                                                : 0;
      const float probability = model.probability(text.size() - lineStart + (next - i), kind);
      const int isBreak =
          coder.codeBit(text.size() < original.size() && original[text.size()] == '\r',
                        static_cast<BitProbability32>(static_cast<double>(probability) * 4294967296.0));
      model.update(isBreak);
      if (isBreak) {
        append(text, kLineBreak);
        lineStart = text.size();
      } else {
        text.push_back(' ');
      }
    } else {
      if (byte == kEscape && i + 1 < joined.size()) ++i;
      text.push_back(joined[i]);
    }
  }
  return text;
}

}  // namespace silpack::webster
