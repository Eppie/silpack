#include "files/xml/xml_model.h"

#include <algorithm>

#include "core/contexts/tar_contexts.h"
#include "core/contexts/text_contexts.h"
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
  bindContexts(textContexts(), document_.words(), contexts);
  bindContexts(wordContexts(), document_, contexts);
  bindContexts(dataContexts(), document_, contexts);
  bindContexts(tarContexts(), document_.tar(), contexts);
  return contexts;
}

std::vector<Aspect> XmlModel::aspects() const {
  using Detail = Aspect::Detail;
  return {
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

std::vector<Aspect> XmlModel::mainAspects() const {
  return {
      {"text, tag or attribute", kParts, [this] { return part(); }, Aspect::Detail::kBitsSoFar},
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
  document_.next(byte);
  const WordState& words = document_.words();
  advance(byte, words, hashOf({part(), elementClass(), fileKind()}));
}

std::vector<Context> XmlModel::refinerContexts() const {
  const WordState& words = document_.words();
  return refiners(words, {"setting and last byte", [&] {
                            return hashOf({part(), elementClass(), fileKind(), history_.lastBytes() & 255});
                          }});
}

}  // namespace silpack::xml
