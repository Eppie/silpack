#include "files/webster/dictionary_model.h"

#include <algorithm>
#include <array>
#include <string_view>

#include "core/contexts/english_contexts.h"
#include "core/hash.h"
#include "files/webster/entry_contexts.h"

namespace silpack::webster {
namespace {

/// Boils a hash down to a number less than 2^bits.
std::size_t toBits(std::uint64_t hash, int bits) { return hashOf({hash}) >> (64 - bits); }

// Contexts that take few values, even in the whole file, need less room than the others.
constexpr std::array<std::string_view, 15> kFewValues = {
    "last 1 byte", "last 2 bytes", "bytes 2-3", "bytes 1 and 3", "kinds of bytes 2-4", "kinds of bytes 1-6",
    "nothing", "expected byte, length", "all expected bytes", "place, last byte",
    "headword like the one before", "headword again", "next known word", "recent letter, how long ago",
    "recent letter, last letter"};
constexpr std::array<std::string_view, 8> kSomeValues = {
    "last 3 bytes", "bytes 2-4", "bytes 3-5", "expected byte, last 2 bytes", "place, last 2 bytes",
    "last 2 bytes, kind of paragraph", "last 3 bytes of plain text", "spelled like the headword, part of speech"};

// Those of the latest words, and of long strings of bytes, take the most values and gain from
// more room.
constexpr std::array<std::string_view, 9> kManyValues = {
    "last 6 bytes",  "last 7 bytes",  "last 8 bytes",        "last 10 bytes", "last 12 bytes",
    "last 16 bytes", "last 20 bytes", "2 tokens, last byte", "3 tokens"};

}  // namespace

int DictionaryModel::tableBitsOf(std::string_view contextName) const {
  if (std::ranges::find(kFewValues, contextName) != kFewValues.end()) return tableBits() - 2;
  if (std::ranges::find(kSomeValues, contextName) != kSomeValues.end()) return tableBits() - 1;
  if (contextName.starts_with("word + ") || std::ranges::find(kManyValues, contextName) != kManyValues.end())
    return tableBits() + 1;
  return tableBits();
}

std::vector<Context> DictionaryModel::contexts() const {
  std::vector<Context> contexts;
  bindContexts(englishContexts(), state_.words(), contexts);
  bindContexts(entryContexts(), state_, contexts);
  return contexts;
}

std::vector<Context> DictionaryModel::refinerContexts() const {
  const EnglishWords& words = state_.words();
  return {
      {"word so far, word before", [&] { return hashOf({words.current(), words.previous(1)}); }},
      {"place, last byte", [&] { return hashOf({state_.place(), state_.history().lastBytes() & 0xFF}); }},
  };
}

std::vector<Aspect> DictionaryModel::aspects() const {
  using Detail = Aspect::Detail;
  const EnglishWords& words = state_.words();
  return {
      {"place", EntryState::kPlaces, [&] { return state_.place(); }},
      {"element, bits so far", kElements + 1, [&] { return static_cast<std::size_t>(state_.element()); },
       Detail::kBitsSoFar},
      {"length of the word, length of the word before", 16 * 8,
       [&] {
         return std::min<std::size_t>(words.length(), 15) * 8 + std::min<std::size_t>(words.lengthOf(1), 7);
       }},
      {"last tag", 256 * 4,
       [&] { return state_.tags(1) * 4 + std::min<std::size_t>(state_.lengthSinceTag(), 3); }, Detail::kNone},
      {"how the word follows the headword", 32 * 8,
       [&] {
         const std::size_t kind = state_.element() == Element::kHeadword       ? 0
                                  : state_.inlineElement() == Element::kNone   ? 1
                                  : state_.inlineElement() == Element::kItalic ? 2
                                                                               : 3;
         return ((state_.likeHeadword().record() & 31) * 4 + kind) * 2 + (words.length() > 0);
       }},
      {"how long ago a word started like this", 16 * 4,
       [&] { return words.recentDistance() * 4 + std::min<std::size_t>(words.length(), 3); },
       Detail::kMatchAndPosition},
      {"kind of paragraph, punctuation", 256,
       [&] { return toBits(hashOf({state_.paragraphKind(), words.punctuation()}), 8); }},
      {"place, last byte", 4096,
       [&] { return toBits(hashOf({state_.place(), state_.history().lastBytes() & 0xFF}), 12); },
       Detail::kNone},
      {"last word", 1024, [&] { return toBits(words.previous(1), 10); }, Detail::kMatch},
      {"word before the last", 1024, [&] { return toBits(words.previous(2), 10); }, Detail::kNone},
      {"word so far", 4096, [&] { return toBits(words.current(), 12); }, Detail::kNone},
      {"word so far, word before", 4096,
       [&] { return toBits(hashOf({words.current(), words.previous(1)}), 12); }, Detail::kNone},
      {"word so far, place", 16384, [&] { return toBits(hashOf({words.current(), state_.place()}), 14); },
       Detail::kNone},
  };
}

std::vector<Aspect> DictionaryModel::mainAspects() const {
  return {
      {"element, bits so far", kElements + 1, [&] { return static_cast<std::size_t>(state_.element()); },
       Aspect::Detail::kBitsSoFar},
      {"length of the word", 16, [&] { return std::min<std::size_t>(state_.words().length(), 15); }},
      {"place", EntryState::kPlaces, [&] { return state_.place(); }},
      {"word so far", 4096, [&] { return toBits(state_.words().current(), 12); }, Aspect::Detail::kNone},
  };
}

}  // namespace silpack::webster
