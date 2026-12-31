#include "files/mozilla/mozilla_text_model.h"

#include <algorithm>
#include <array>

#include "core/contexts/plain_text_contexts.h"
#include "core/hash.h"
#include "core/text/structured_text_contexts.h"

namespace silpack::mozilla {
namespace {

using text::TextKind;

TextKind kindOf(std::string_view extension) {
  if (extension == "js" || extension == "css") return TextKind::kCode;
  if (extension == "xml" || extension == "xul" || extension == "html" || extension == "rdf")
    return TextKind::kMarkup;
  if (extension == "txt" || extension == "properties") return TextKind::kPlain;
  return TextKind::kScript;
}

}  // namespace

std::vector<text::Section> MozillaTextModel::sections(const std::vector<File*>& files) {
  std::vector<text::Section> result;
  std::size_t end = 0;
  for (const File* file : files) {
    end += file->contents.size();
    result.push_back({end, kindOf(file->extension())});
  }
  return result;
}

MozillaTextModel::MozillaTextModel(const History& history, const std::vector<File*>& files)
    : FileModel(history), state_(history, sections(files), text::TextState::IdentifierMatch::kEnabled) {}

std::size_t MozillaTextModel::setting() const {
  if (state_.kind() == TextKind::kMarkup)
    return state_.markup().insideAttribute() ? 6 : state_.markup().insideTag() ? 5 : 4;
  if (state_.kind() == TextKind::kCode) return static_cast<std::size_t>(state_.code().part());
  return state_.kind() == TextKind::kPlain ? 7 : 8;
}

void MozillaTextModel::next(std::uint8_t byte) {
  state_.next(byte);
  words_.next(state_, setting());
  const auto& code = state_.code();
  const auto shortHash = [](std::uint64_t n) { return static_cast<std::uint32_t>(hashOf({n}) >> 53); };
  const std::array<std::uint32_t, 5> hints = {
      shortHash(code.current()), 2048 + shortHash(code.previous(1)), 4096 + shortHash(code.firstToken()),
      6144 + shortHash(code.nameOfBracket()) / 2, 7168 + static_cast<std::uint32_t>(setting())};
  bytes_.next(byte, hints);
  // Look up continuations of both the entire token and its current
  // component. For example, a capital letter can start a familiar word
  // in an identifier that has never occurred before.
  if (!spelling_.probabilities().empty()) spelling_.update(byte);
  const auto cur = code.current(), prev = code.previous(1), prior = code.previous(2);
  const auto first = code.firstToken(), second = code.previousFirstToken(), name = code.nameOfBracket();
  const auto part = words_.part(0), old = words_.part(1);
  const auto set = setting();
  const auto tail = history_.lastBytes();
  const std::array clues = {hashOf({0, cur}),
                            hashOf({1, cur, prev}),
                            hashOf({2, cur, prior}),
                            hashOf({3, cur, prev, prior}),
                            hashOf({4, cur, first}),
                            hashOf({5, cur, second}),
                            hashOf({6, cur, name}),
                            hashOf({7, cur, state_.section()}),
                            hashOf({8, cur, code.argument(), name}),
                            hashOf({9, cur, code.shape() & 0xffffff}),
                            hashOf({10, cur, set}),
                            hashOf({11, cur, prev, state_.section()}),
                            hashOf({12, part, old}),
                            hashOf({13, part, set}),
                            hashOf({14, part, prev}),
                            hashOf({15, part}),
                            hashOf({16, tail & 65535}),
                            hashOf({17, tail & 0xffffffff}),
                            hashOf({18, tail}),
                            hashOf({19, tail & 65535, set}),
                            hashOf({20, tail & 255, first}),
                            hashOf({21, tail & 255, name}),
                            hashOf({22, code.line()}),
                            hashOf({23, cur, prev, prior, code.previous(3)})};
  spelling_.begin(clues, bytes_.probabilities());
}

std::vector<Context> MozillaTextModel::contexts() const {
  auto contexts = text::structuredTextContexts(state_);
  bindContexts(plainTextContexts().subspan(8), state_.words(), contexts);
  const auto& code = state_.code();
  contexts.push_back(
      {"last property", [&] { return hashOf({code.current(), code.previous(2), setting()}); }});
  contexts.push_back({"identifier, last statement",
                      [&] { return hashOf({code.current(), code.previousFirstToken(), code.previous(1)}); }});
  contexts.push_back({"indent and line", [&] { return hashOf({code.previousIndent(), code.line()}); }});
  contexts.push_back({"identifier part", [&] { return hashOf({words_.part(0), setting()}); }});
  contexts.push_back({"identifier parts", [&] { return hashOf({words_.part(0), words_.part(1)}); }});
  contexts.push_back(
      {"last three parts", [&] { return hashOf({words_.part(0), words_.part(1), words_.part(2)}); }});
  return contexts;
}

std::vector<Context> MozillaTextModel::apmContexts() const {
  const auto& code = state_.code();
  return {
      {"token, setting", [&] { return hashOf({code.current(), setting()}); }},
      {"above, last byte", [&] { return hashOf({code.above(0), history_.lastBytes() & 255}); }},
      {"token before", [&] { return hashOf({code.previous(1), code.tokenLength()}); }},
  };
}

std::vector<MixerContext> MozillaTextModel::firstLayerMixerContexts() const {
  const auto& code = state_.code();
  return {
      {"setting, length of token", 9 * 16,
       [&] { return setting() * 16 + std::min<std::size_t>(code.tokenLength(), 15); }},
      {"setting", 9, [&] { return setting(); }, MixerContext::Detail::kBitsSoFar},
      {"last two shapes", 1024, [&] { return hashOf({code.shape() & 0xFFFF, code.insideToken()}) >> 54; }},
      {"above", 256, [&] { return code.above(0); }},
      {"indent", 256,
       [&] {
         return std::min<std::size_t>(code.previousIndent() / 2, 15) * 16 +
                (code.insideIndent() ? std::min<std::size_t>(code.indent() / 2, 14) : 15);
       }},
      {"last token", 1024, [&] { return code.previous(1) >> 54; }, MixerContext::Detail::kNone},
  };
}

std::vector<MixerContext> MozillaTextModel::secondLayerMixerContexts() const {
  const auto& code = state_.code();
  return {
      {"setting", 9, [&] { return setting(); }, MixerContext::Detail::kBitsSoFar},
      {"last two shapes", 1024, [&] { return hashOf({code.shape() & 0xFFFF, code.insideToken()}) >> 54; }},
      {"token", 1024, [&] { return code.current() >> 54; }, MixerContext::Detail::kNone},
  };
}

FileModel::LearningRates MozillaTextModel::learningRates() const {
  return {.first = 0.0015f,
          .firstLate = 0.0004f,
          .firstHalfway = 1500000.0f,
          .second = 0.002f,
          .firstSetLate = 0.4f,
          .firstSetHalfway = 100000.0f,
          .apmRate = 0.012f,
          .feedbackFraction = 0.75f,
          .normalize = true};
}

}  // namespace silpack::mozilla
