#include "files/xml/xml_model.h"

#include <algorithm>
#include <optional>

#include "core/contexts/english_contexts.h"
#include "core/contexts/tar_contexts.h"
#include "core/contexts/plain_text_contexts.h"
#include "core/hash.h"
#include "files/xml/contexts.h"

namespace silpack::xml {
namespace {

constexpr std::size_t kParts = 4;
constexpr std::size_t kFileKinds = TarState::kMaxKind + 1;

/// Boils a hash down to a number less than 2^bits.
std::size_t toBits(std::uint64_t hash, int bits) { return hashOf({hash}) >> (64 - bits); }

}  // namespace

std::vector<Context> XmlModel::contexts() const {
  std::vector<Context> contexts;
  bindContexts(xmlContexts(), document_, contexts);
  bindContexts(plainTextContexts(), document_.words(), contexts);
  bindContexts(wordContexts(), document_, contexts);
  bindContexts(dataContexts(), document_, contexts);
  bindContexts(tarContexts(), document_.tar(), contexts);
  // The first eight contexts repeat the word combinations in plainTextContexts().
  for (const auto& context : englishContexts().subspan(8)) {
    contexts.push_back({context.name,
                        [this, context]() -> std::optional<std::uint64_t> {
                          if (!insideText()) return std::nullopt;
                          return context.value(forms_);
                        },
                        context.ignoresCase});
  }
  // The W3C specifications repeat passages with different tags and line breaks.
  auto expect = [this](std::uint64_t extra) -> std::optional<std::uint64_t> {
    if (!insideText() || !match_.hasMatch()) return std::nullopt;
    return hashOf({match_.expected(), match_.expectsGap(), match_.isGapPending(), extra});
  };
  contexts.push_back({"matching letters", [expect] { return expect(0); }, true});
  contexts.push_back(
      {"matching letters, length", [this, expect] { return expect(match_.lengthLevel()); }, true});
  contexts.push_back(
      {"matching letters, next", [this, expect] { return expect(match_.expectedAfter()); }, true});
  contexts.push_back({"matching letters, element", [this, expect] { return expect(elementClass()); }, true});
  contexts.push_back(
      {"matching letters, last byte", [this, expect] { return expect(history_.lastBytes() & 255); }, true});
  return contexts;
}

std::vector<MixerContext> XmlModel::firstLayerMixerContexts() const {
  using Detail = MixerContext::Detail;
  return {
      {"matching letters", 64,
       [this] { return 4 * match_.lengthLevel() + 2u * match_.expectsGap() + match_.isGapPending(); },
       Detail::kNone},
      {"text, tag or attribute", kParts, [this] { return part(); }, Detail::kBitsSoFar},
      {"open element", 128, [this] { return elementClass() % 128; }},
      {"place in the word or value", 256, [this] { return placeInUnit(); }},
      {"length of the value", kParts * 8,
       [this] {
         const XmlState& xml = document_.xml();
         return part() * 8 + (xml.insideValue() ? std::min<std::size_t>(xml.valueLength(), 7) : 0);
       }},
      {"last tag", 1024 * kParts,
       [this] { return toBits(document_.xml().recentTag(0), 10) * kParts + part(); }, Detail::kNone},
      {"last word, or field", 1024,
       [this] { return toBits(insideText() ? document_.words().previous(1) : document_.xml().field(), 10); },
       Detail::kMatch},
      {"kind of file", kFileKinds * kParts, [this] { return fileKind() * kParts + part(); }},
      {"kind of file, bits so far", kFileKinds, [this] { return fileKind(); }, Detail::kBitsSoFar},
  };
}

std::vector<MixerContext> XmlModel::secondLayerMixerContexts() const {
  return {
      {"text, tag or attribute", kParts, [this] { return part(); }, MixerContext::Detail::kBitsSoFar},
      {"open element", 256, [this] { return elementClass(); }},
  };
}

std::uint64_t XmlModel::currentUnit() const {
  return insideText() ? document_.words().current() : document_.xml().sinceBracket();
}

std::size_t XmlModel::elementClass() const { return hashOf({document_.xml().openElement(0), part()}) >> 56; }

std::size_t XmlModel::placeInUnit() const {
  const XmlState& xml = document_.xml();
  const WordState& words = document_.words();
  if (!insideText()) {
    return 128 + part() * 16 + (xml.insideValue() ? std::min<std::size_t>(xml.valueLength(), 15) : 0);
  }
  const std::size_t separator = words.separator() == ' ' ? 1 : words.separator() == ',' ? 2 : 0;
  return std::min<std::size_t>(words.letters().size(), 15) * 8 + separator * 2 + (words.previous(1) != 0);
}

void XmlModel::next(std::uint8_t byte) {
  if (!clues_.empty()) {
    continuations_.update(byte);
    clues_.clear();
  }
  const bool text = insideText();
  document_.next(byte);
  if (insideText() || text) readText(byte);
  if (insideText() && proseFile()) recall();
}

// Compare the spelling forecast with the continuations seen in this element
// or in speech by the same character. Learn only from bytes predicted as prose.
void XmlModel::recall() {
  const auto note = [&](std::uint64_t clue) { clues_.push_back(hashOf({clue, clues_.size()})); };
  const auto prefix = forms_.current();
  const auto tail = history_.lastBytes();
  const auto element = elementClass();
  const auto speaker = document_.values().speaker();
  for (std::size_t n = 1; n <= 7; ++n) note(tail & ((std::uint64_t{1} << (8 * n)) - 1));
  note(tail);
  note(prefix);
  note(hashOf({prefix, element}));
  note(hashOf({prefix, speaker}));
  note(hashOf({prefix, forms_.punctuation()}));
  note(hashOf({prefix, forms_.previous(1), forms_.previous(2)}));
  note(hashOf({prefix, forms_.ending(1), forms_.ending(2)}));
  note(hashOf({prefix, match_.expected(), match_.hasMatch()}));
  for (std::size_t i = 1; i <= 5; ++i) {
    note(hashOf({prefix, forms_.previous(i)}));
    note(hashOf({prefix, forms_.stem(i)}));
    note(hashOf({prefix, forms_.ending(i)}));
    note(hashOf({prefix, forms_.previous(i), element}));
    note(hashOf({prefix, forms_.previous(i), speaker}));
    note(hashOf({tail & 65535, forms_.ending(i)}));
    note(hashOf({tail & 16777215, forms_.previous(i)}));
  }
  continuations_.begin(clues_, spelling_.probabilities());
}

void XmlModel::readText(std::uint8_t byte) {
  match_.next(byte);
  if (!proseFile()) return readWord(byte);
  const std::array<std::uint32_t, 3> tokens = {
      byte, 256u + static_cast<std::uint32_t>(elementClass()),
      512u + static_cast<std::uint32_t>(document_.words().previous(1) >> 52)};
  const auto readByte = [&] {
    spelling_.learn(byte);
    spelling_.advance(tokens);
  };
  assistant_.together(readByte, [&] { readWord(byte); });
}

void XmlModel::readWord(std::uint8_t byte) {
  const auto lower = static_cast<std::uint8_t>(byte | 32);
  if (lower >= 'a' && lower <= 'z') {
    forms_.letter(lower);
    if (proseFile()) words_.next(byte, forms_.current(), {});
  } else {
    const bool completed = forms_.length() != 0;
    forms_.separator(byte);
    if (!proseFile()) return;
    // A stage direction, a line of dialogue and a technical definition
    // have different vocabularies. Advance once per separator and let
    // the current prefix select which continuations can follow.
    std::array<std::uint32_t, 7> tokens{};
    std::size_t n = 0;
    tokens[n++] = byte;
    tokens[n++] = 256u + static_cast<std::uint32_t>(elementClass());
    tokens[n++] = 512u + static_cast<std::uint32_t>(fileKind());
    if (completed) {
      tokens[n++] = 1024u + static_cast<std::uint32_t>(forms_.previous(1) >> 50);
      tokens[n++] = 17408u + static_cast<std::uint32_t>(forms_.ending(1) >> 52);
      tokens[n++] = 21504u + static_cast<std::uint32_t>(forms_.stem(1) >> 51);
      tokens[n++] = 29696u + static_cast<std::uint32_t>(forms_.previous(2) >> 53);
    }
    words_.next(byte, 0, std::span(tokens).first(n));
  }
}

std::vector<Context> XmlModel::apmContexts() const {
  const WordState& words = document_.words();
  return {
      {"word so far, word before", [&words] { return hashOf({words.current(), words.previous(1)}); }},
      {"setting and last byte",
       [this] { return hashOf({part(), elementClass(), fileKind(), history_.lastBytes() & 255}); }},
      {"matching letters",
       [this] {
         return hashOf({match_.expected(), match_.lengthLevel(), match_.expectsGap(), match_.isGapPending()});
       }},
  };
}

}  // namespace silpack::xml
