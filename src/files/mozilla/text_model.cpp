#include "files/mozilla/text_model.h"

#include <algorithm>
#include <array>

#include "core/contexts/text_contexts.h"
#include "core/hash.h"
#include "files/samba/text_contexts.h"

namespace silpack::mozilla {
namespace {

using samba::TextKind;

TextKind kindOf(std::string_view extension) {
  if (extension == "js" || extension == "css") return TextKind::kCode;
  if (extension == "xml" || extension == "xul" || extension == "html" || extension == "rdf")
    return TextKind::kMarkup;
  if (extension == "txt" || extension == "properties") return TextKind::kPlain;
  return TextKind::kScript;
}

std::vector<samba::Section> sections(const std::vector<File*>& files) {
  std::vector<samba::Section> result;
  std::size_t end = 0;
  for (const File* file : files) {
    end += file->contents.size();
    result.push_back({end, kindOf(file->extension())});
  }
  return result;
}

}  // namespace

TextModel::TextModel(const History& history, const std::vector<File*>& files)
    : FileModel(history), state_(history, sections(files)) {}

std::size_t TextModel::setting() const {
  if (state_.kind() == TextKind::kMarkup)
    return state_.markup().insideAttribute() ? 6 : state_.markup().insideTag() ? 5 : 4;
  if (state_.kind() == TextKind::kCode) return static_cast<std::size_t>(state_.code().part());
  return state_.kind() == TextKind::kPlain ? 7 : 8;
}

void TextModel::next(std::uint8_t byte) {
  // Mozilla uses the token history contexts for scripts and stylesheets.
  // Matching across identifier changes belongs to the Samba source model.
  state_.next(byte, samba::TextState::IdentifierMatch::kDisabled);
  words_.next(state_, setting());
  const auto& code = state_.code();
  const auto shortHash = [](std::uint64_t n) { return static_cast<std::uint32_t>(hashOf({n}) >> 53); };
  const std::array<std::uint32_t, 5> hints = {
      shortHash(code.current()), 2048 + shortHash(code.previous(1)), 4096 + shortHash(code.firstToken()),
      6144 + shortHash(code.nameOfBracket()) / 2, 7168 + static_cast<std::uint32_t>(setting())};
  bytes_.next(byte, hints);
}

std::vector<Context> TextModel::contexts() const {
  auto contexts = samba::textContexts(state_);
  bindContexts(textContexts().subspan(8), state_.words(), contexts);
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

std::vector<Context> TextModel::refinerContexts() const {
  const auto& code = state_.code();
  return {
      {"token, setting", [&] { return hashOf({code.current(), setting()}); }},
      {"above, last byte", [&] { return hashOf({code.above(0), history_.lastBytes() & 255}); }},
      {"token before", [&] { return hashOf({code.previous(1), code.tokenLength()}); }},
  };
}

std::vector<Aspect> TextModel::aspects() const {
  const auto& code = state_.code();
  return {
      {"setting, length of token", 9 * 16,
       [&] { return setting() * 16 + std::min<std::size_t>(code.tokenLength(), 15); }},
      {"setting", 9, [&] { return setting(); }, Aspect::Detail::kBitsSoFar},
      {"last two shapes", 1024, [&] { return hashOf({code.shape() & 0xFFFF, code.insideToken()}) >> 54; }},
      {"above", 256, [&] { return code.above(0); }},
      {"indent", 256,
       [&] {
         return std::min<std::size_t>(code.previousIndent() / 2, 15) * 16 +
                (code.insideIndent() ? std::min<std::size_t>(code.indent() / 2, 14) : 15);
       }},
      {"last token", 1024, [&] { return code.previous(1) >> 54; }, Aspect::Detail::kNone},
  };
}

std::vector<Aspect> TextModel::mainAspects() const {
  const auto& code = state_.code();
  return {
      {"setting", 9, [&] { return setting(); }, Aspect::Detail::kBitsSoFar},
      {"last two shapes", 1024, [&] { return hashOf({code.shape() & 0xFFFF, code.insideToken()}) >> 54; }},
      {"token", 1024, [&] { return code.current() >> 54; }, Aspect::Detail::kNone},
  };
}

FileModel::LearningRates TextModel::learningRates() const {
  return {.first = 0.0015f,
          .firstLate = 0.0004f,
          .firstHalfway = 1500000.0f,
          .second = 0.002f,
          .firstSetLate = 0.4f,
          .firstSetHalfway = 100000.0f,
          .refiner = 0.012f};
}

}  // namespace silpack::mozilla
