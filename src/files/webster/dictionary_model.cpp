#include "files/webster/dictionary_model.h"

#include <algorithm>

#include "core/contexts/english_contexts.h"
#include "core/hash.h"
#include "files/webster/entry_contexts.h"

namespace silpack::webster {
namespace {

/// Boils a hash down to a number less than 2^bits.
std::size_t toBits(std::uint64_t hash, int bits) { return hashOf({hash}) >> (64 - bits); }

}  // namespace

std::vector<Context> DictionaryModel::contexts() const {
  std::vector<Context> contexts;
  bindContexts(englishContexts(), state_.words(), contexts);
  bindContexts(entryContexts(), state_, contexts);
  return contexts;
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
      {"last word", 1024, [&] { return toBits(words.previous(1), 10); }, Detail::kMatch},
  };
}

std::vector<Aspect> DictionaryModel::mainAspects() const {
  return {
      {"element, bits so far", kElements + 1, [&] { return static_cast<std::size_t>(state_.element()); },
       Aspect::Detail::kBitsSoFar},
      {"length of the word", 16, [&] { return std::min<std::size_t>(state_.words().length(), 15); }},
  };
}

}  // namespace silpack::webster
