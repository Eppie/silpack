#include "files/samba/samba_text_model.h"

#include <algorithm>

#include "core/hash.h"
#include "core/text/structured_text_contexts.h"

namespace silpack::samba {
namespace {

std::size_t toBits(std::uint64_t hash, int bits) { return hashOf({hash}) >> (64 - bits); }

// Common punctuation and whitespace get their own four-bit codes.
// This keeps syntax for twice as many bytes as the literal pattern.
unsigned roleOf(std::uint8_t kind) {
  switch (kind) {
    case 'a': return 1;
    case 'A': return 2;
    case '0': return 3;
    case ' ': return 4;
    case '\t': return 5;
    case '\n': return 6;
    case '_': return 7;
    case '(': return 8;
    case ')': return 9;
    case '"': return 10;
    case '.': return 11;
    case ',': return 12;
    case ';': return 13;
    case '*': return 14;
    default: return 15;
  }
}

}  // namespace

void SambaTextModel::splitWord() {
  if (prefix_) {
    letters_ <<= 5;
    previous_ = std::exchange(prefix_, 0);
  }
  wasLower_ = false;
}

void SambaTextModel::next(std::uint8_t byte) {
  state_.next(byte);
  if (!names_) return;
  // Share spelling between manual text, comments and the parts of
  // identifiers, even when one uses capitals and another uses underscores.
  const auto lower = static_cast<std::uint8_t>(byte | 32);
  const bool letter = lower >= 'a' && lower <= 'z';
  if (state_.words().insideText() && letter) {
    if (wasLower_ && byte != lower) splitWord();
    letters_ = (letters_ << 5) | (lower - 'a' + 1u);
    prefix_ = hashOf({prefix_, lower});
    wasLower_ = (byte == lower);
  } else
    splitWord();

  // Keep the case pattern and literal operators separately. For instance,
  // a comma after a name may call for a space, even for an unseen name.
  std::uint8_t kind = byte;
  if (letter)
    kind = byte == lower ? 'a' : 'A';
  else if (byte >= '0' && byte <= '9')
    kind = '0';
  const auto role = roleOf(kind);
  shape_ = shape_ << 8 | kind;
  style_ = style_ << 4 | role;
  classes_ = classes_ << 2 | (role < 4 ? role : 0u);
  if (kind != previousKind_ || role >= 8) runs_ = runs_ << 8 | kind;
  previousKind_ = kind;
  if (role >= 8) punctuation_ = punctuation_ << 8 | kind;
  if (kind <= 32 || role >= 8) separators_ = separators_ << 8 | kind;
  names_->next(byte, state_, style_);
}

std::size_t SambaTextModel::setting() const {
  switch (state_.kind()) {
    case text::TextKind::kCode: return static_cast<std::size_t>(state_.code().part());  // 0 to 3
    case text::TextKind::kScript: return 4;
    case text::TextKind::kPlain: return 5;
    case text::TextKind::kManual: return 6;
    case text::TextKind::kTex: return 7;
    case text::TextKind::kMarkup:
      return state_.markup().insideAttribute() ? 10 : state_.markup().insideTag() ? 9 : 8;
    case text::TextKind::kPdfFrame: return 11;
    case text::TextKind::kPdfPage:
      return state_.page().insideString() ? 12 : state_.page().insideMove() ? 13 : 14;
  }
  return 15;
}

int SambaTextModel::tableBits() const { return state_.size() < kLongText ? 20 : 22; }

std::vector<Context> SambaTextModel::contexts() const {
  auto contexts = text::structuredTextContexts(state_);
  if (!names_) return contexts;
  const auto& c = state_.code();
  for (const unsigned n : {2u, 3u, 4u, 5u, 7u, 10u}) {
    contexts.push_back({"letters, no case or format",
                        [this, n]() -> std::optional<std::uint64_t> {
                          if (!state_.words().insideText()) return {};
                          return hashOf({letters_ & ((1ull << (n * 5)) - 1), n});
                        },
                        true});
  }
  contexts.push_back({"word part, previous", [&] { return hashOf({prefix_, previous_}); }, true});
  contexts.push_back(
      {"word part, setting", [&] { return hashOf({prefix_, setting(), shape_ & 255}); }, true});
  contexts.push_back({"recent style", [&] { return hashOf({shape_, c.current()}); }});
  contexts.push_back({"word shape", [&] { return hashOf({shape_ & 0xffffffff, setting(), c.previous(1)}); }});
  contexts.push_back(
      {"recent type", [&] { return hashOf({shape_ & 0xffff, c.shape() & 0xffff, setting()}); }});
  contexts.push_back(
      {"last style", [&] { return hashOf({shape_ & 0xffffffff, history_.lastBytes() & 0xffff}); }});
  for (const unsigned n : {3u, 5u, 8u}) {
    contexts.push_back({"syntax, current run", [this, n] {
                          return hashOf({shape_ & (~std::uint64_t{0} >> (64 - 8 * n)), setting(), n});
                        }});
  }
  for (const unsigned n : {5u, 9u, 15u}) {
    contexts.push_back({"syntax, earlier runs", [this, n] {
                          return hashOf(
                              {style_ & (~std::uint64_t{0} >> (64 - 4 * n)), history_.lastBytes() & 255, n});
                        }});
  }
  contexts.push_back(
      {"syntax, rough, recent", [&] { return hashOf({runs_ & 0xffffffff, history_.lastBytes() & 0xffff}); }});
  contexts.push_back(
      {"syntax, punctuation", [&] { return hashOf({punctuation_ & 0xffffff, shape_ & 0xffff, setting()}); }});
  contexts.push_back(
      {"syntax, separators", [&] { return hashOf({separators_ & 0xffffffff, shape_ & 0xffff, setting()}); }});
  contexts.push_back(
      {"syntax, letters", [&] { return hashOf({classes_ & 0xfffffff, history_.lastBytes() & 255}); }});
  return contexts;
}

std::vector<MixerContext> SambaTextModel::firstLayerMixerContexts() const {
  using Detail = MixerContext::Detail;
  const text::SourceCodeState& code = state_.code();
  return {
      {"setting, length of token", kSettings * 16,
       [&] { return setting() * 16 + std::min<std::size_t>(code.tokenLength(), 15); }},
      {"setting, bits so far", kSettings, [&] { return setting(); }, Detail::kBitsSoFar},
      {"last two shapes", 1024, [&] { return toBits((code.shape() & 0xFFFF) * 2 + code.insideToken(), 10); }},
      {"bracket, argument; or letters", 1024,
       [&] {
         if (state_.kind() == text::TextKind::kCode || state_.kind() == text::TextKind::kScript) {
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

std::vector<MixerContext> SambaTextModel::secondLayerMixerContexts() const {
  const text::SourceCodeState& code = state_.code();
  return {
      {"setting", kSettings, [&] { return setting(); }, MixerContext::Detail::kBitsSoFar},
      {"last two shapes", 1024, [&] { return toBits((code.shape() & 0xFFFF) * 2 + code.insideToken(), 10); }},
  };
}

}  // namespace silpack::samba
