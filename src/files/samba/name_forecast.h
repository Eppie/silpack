#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include "core/hash.h"
#include "core/model/word_prefix_predictor.h"
#include "core/text/text_state.h"
#include "files/samba/scope_forecast.h"
#include "files/samba/word_memory.h"

namespace silpack::samba {

// Spell an identifier from the roles of the preceding names. Names with
// a common prefix or suffix at an underscore often play the same role.
// The network advances once per separator, with a separate choice of
// letters at each prefix of the name. It also sees words in the manuals.
class NameForecast {
 public:
  void next(std::uint8_t byte, const text::TextState& state, std::uint64_t style) {
    spell(byte, state, style);
    words_.next(state, probabilities(), scope_);
  }

  std::span<const float> wordProbabilities() const { return words_.probabilities(); }

 private:
  void spell(std::uint8_t byte, const text::TextState& state, std::uint64_t style) {
    // The layout of the PDF is handled by text::PdfPage, and the words have
    // already occurred in another version of the manual.
    hidden_ = state.kind() == text::TextKind::kPdfPage || state.kind() == text::TextKind::kPdfFrame;
    // On a section change this byte still belongs to the previous file.
    const bool parse = state.kind() == text::TextKind::kCode && state.section() == section_;
    if (section_ != state.section()) {
      scope_.reset();
      section_ = state.section();
    }
    if (hidden_) return;
    if (parse) scope_.observe(state.history().bytes(), state.code());

    const auto lower = static_cast<std::uint8_t>(byte | 32);
    if ((lower >= 'a' && lower <= 'z') || (byte >= '0' && byte <= '9') || byte == '_') {
      name_ = hashOf({name_, byte});
      if (byte == '_') {
        if (!firstPart_) firstPart_ = part_;
        part_ = 0;
      } else {
        part_ = hashOf({part_, lower});
      }
      ++length_;
      network_.next(byte, name_, {});
      if (parse) scope_.forecast(state.history().bytes(), network_.probabilities());
      return;
    }

    const auto& code = state.code();
    std::array<std::uint32_t, 14> tokens{};
    std::size_t n = 0;
    tokens[n++] = byte;
    tokens[n++] =
        256u + static_cast<std::uint32_t>(state.kind()) * 4 + static_cast<std::uint32_t>(code.part());
    if (length_) {
      tokens[n++] = 32768u + static_cast<std::uint32_t>(name_ >> 49);
      tokens[n++] = 8192u + static_cast<std::uint32_t>(part_ >> 51);
      if (firstPart_) tokens[n++] = 4096u + static_cast<std::uint32_t>(firstPart_ >> 52);
      tokens[n++] = 512u + static_cast<std::uint32_t>(std::min<std::size_t>(length_, 31));
    }
    tokens[n++] = 2048u + static_cast<std::uint32_t>(hashOf({code.shape() & 0xffff}) >> 53);
    if (code.nameOfBracket()) {
      const auto argument = hashOf({code.nameOfBracket(), code.argument()});
      tokens[n++] = 16384u + static_cast<std::uint32_t>(argument >> 50);
    }
    if (parse && scope_.semanticRole()) {
      tokens[n++] = 320u + scope_.semanticRole();
      if (scope_.semanticType())
        tokens[n++] = 1024u + static_cast<std::uint32_t>(scope_.semanticType() >> 54);
    }
    // Indentation and the most recent five character classes help
    // distinguish argument lists and statements that use similar names.
    tokens[n++] = 544u + static_cast<std::uint32_t>(std::min<std::size_t>(code.depth(), 15));
    tokens[n++] = 576u + static_cast<std::uint32_t>(std::min<std::size_t>(code.indent(), 63));
    tokens[n++] = 65536u + static_cast<std::uint32_t>(hashOf({style & 0xFFFFFu}) >> 52);
    network_.next(byte, 0, std::span(tokens).first(n));
    if (parse) scope_.forecast(state.history().bytes(), network_.probabilities());
    name_ = part_ = firstPart_ = length_ = 0;
  }

 public:
  std::span<const float> probabilities() const {
    static constexpr auto uniform = [] {
      std::array<float, 256> values{};
      values.fill(1.0f / 256);
      return values;
    }();
    return hidden_ ? std::span<const float>(uniform) : network_.probabilities();
  }

  std::span<const float> scopeProbabilities() const { return scope_.probabilities(); }

 private:
  WordMemory words_;
  ScopeForecast scope_;
  std::size_t section_ = 0;
  WordPrefixPredictor network_{{.tokenCount = 65536 + 4096,
                                .hiddenSize = 160,
                                .bpttWindow = 80,
                                .recurrentLearningRate = 0.002f,
                                .outputLearningRate = 0.025f}};
  std::uint64_t name_ = 0;
  std::uint64_t part_ = 0;
  std::uint64_t firstPart_ = 0;
  std::size_t length_ = 0;
  bool hidden_ = false;
};

}  // namespace silpack::samba
