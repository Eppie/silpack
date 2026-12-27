#include "files/samba/text_model.h"

#include <algorithm>

#include "core/hash.h"
#include "files/samba/text_contexts.h"

namespace silpack::samba {
namespace {

std::size_t toBits(std::uint64_t hash, int bits) { return hashOf({hash}) >> (64 - bits); }

}  // namespace

std::size_t TextModel::setting() const {
  switch (state_.kind()) {
    case TextKind::kCode: return static_cast<std::size_t>(state_.code().part());  // 0 to 3
    case TextKind::kScript: return 4;
    case TextKind::kPlain: return 5;
    case TextKind::kManual: return 6;
    case TextKind::kTex: return 7;
    case TextKind::kMarkup:
      return state_.markup().insideAttribute() ? 10 : state_.markup().insideTag() ? 9 : 8;
    case TextKind::kPdfFrame: return 11;
    case TextKind::kPdfPage: return state_.page().insideString() ? 12 : state_.page().insideMove() ? 13 : 14;
  }
  return 15;
}

int TextModel::tableBits() const {
  constexpr std::size_t kLongText = 4'000'000;
  return state_.size() < kLongText ? 20 : 22;
}

std::vector<Context> TextModel::contexts() const { return textContexts(state_); }

std::vector<Aspect> TextModel::aspects() const {
  using Detail = Aspect::Detail;
  const CodeState& code = state_.code();
  return {
      {"setting, length of token", kSettings * 16,
       [&] { return setting() * 16 + std::min<std::size_t>(code.tokenLength(), 15); }},
      {"setting, bits so far", kSettings, [&] { return setting(); }, Detail::kBitsSoFar},
      {"last two shapes", 1024, [&] { return toBits((code.shape() & 0xFFFF) * 2 + code.insideToken(), 10); }},
      {"bracket, argument; or letters", 1024,
       [&] {
         if (state_.kind() == TextKind::kCode || state_.kind() == TextKind::kScript) {
           return toBits(
               hashOf({static_cast<std::uint8_t>(code.bracket()), std::min<std::size_t>(code.argument(), 7),
                       std::min<std::size_t>(code.depth(), 7)}),
               10);
         }
         const LetterMatch& letters = state_.letters();
         return toBits(
             hashOf({setting(), letters.lengthLevel(), letters.expectsGap(), letters.isGapPending()}), 10);
       }},
      {"above", 256, [&] { return code.above(0); }},
      {"indent", 256,
       [&] {
         return std::min<std::size_t>(code.previousIndent() / 4, 15) * 16 +
                (code.insideIndent() ? std::min<std::size_t>(code.indent() / 4, 14) : 15);
       }},
      {"last token", 1024, [&] { return toBits(code.previous(1), 10); }, Detail::kNone},
  };
}

std::vector<Aspect> TextModel::mainAspects() const {
  const CodeState& code = state_.code();
  return {
      {"setting", kSettings, [&] { return setting(); }, Aspect::Detail::kBitsSoFar},
      {"last two shapes", 1024, [&] { return toBits((code.shape() & 0xFFFF) * 2 + code.insideToken(), 10); }},
  };
}

void TextModel::next(std::uint8_t byte) {
  state_.next(byte);
  const WordState& words = state_.words();
  advance(byte, words, hashOf({setting(), state_.code().shape() & 255}));
}

std::vector<Context> TextModel::refinerContexts() const {
  const WordState& words = state_.words();
  return refiners(
      words, {"setting and last byte",
              [&] { return hashOf({setting(), state_.code().shape() & 255, history_.lastBytes() & 255}); }});
}

}  // namespace silpack::samba
