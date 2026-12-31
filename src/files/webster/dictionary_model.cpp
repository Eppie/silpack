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
constexpr std::array<std::string_view, 13> kFewValues = {"last 1 byte",
                                                         "last 2 bytes",
                                                         "bytes 2-3",
                                                         "bytes 1 and 3",
                                                         "kinds of bytes 2-4",
                                                         "kinds of bytes 1-6",
                                                         "nothing",
                                                         "expected byte, length",
                                                         "all expected bytes",
                                                         "place, last byte",
                                                         "headword again",
                                                         "recent letter, how long ago",
                                                         "recent letter, last letter"};
constexpr std::array<std::string_view, 8> kSomeValues = {"last 3 bytes",
                                                         "bytes 2-4",
                                                         "bytes 3-5",
                                                         "expected byte, last 2 bytes",
                                                         "place, last 2 bytes",
                                                         "last 2 bytes, kind of paragraph",
                                                         "last 3 bytes of plain text",
                                                         "spelled like the headword, part of speech"};

// Those of the latest words, and of long strings of bytes, take the most values and gain from
// more room.
constexpr std::array<std::string_view, 9> kManyValues = {
    "last 6 bytes",  "last 7 bytes",  "last 8 bytes",        "last 10 bytes", "last 12 bytes",
    "last 16 bytes", "last 20 bytes", "2 tokens, last byte", "3 tokens"};

}  // namespace

void DictionaryModel::continueFrom(DictionaryModel& other) {
  lexicon_ = other.lexicon_;
  derivatives_ = other.derivatives_;
  state_.continueFrom(other.state_);
  cooccurrence_ = other.cooccurrence_;
  roles_.continueFrom(other.roles_);
  grammar_ = other.grammar_;
  bytes_.continueFrom(other.bytes_);
  words_.continueFrom(other.words_);
}

void DictionaryModel::next(std::uint8_t byte) {
  const bool wasWord = state_.words().length() > 0;
  // The models predict the code, but syntax and grammar still see the whole word.
  const auto word = common_ ? common_->spelling(byte) : std::string_view{};
  if (word.empty())
    state_.next(byte);
  else
    for (const auto c : word) state_.next(static_cast<std::uint8_t>(c));
  if ((!word.empty() || wasWord) && state_.words().length() == 0) roles_.add(state_.words());
  grammar_.next(byte, state_, roles_);
  lexicon_.next(byte, state_);
  derivatives_.next(byte, state_);
  cooccurrence_.next(byte, state_);
  assistant_.together([&] { bytes_.next(byte, state_); }, [&] { words_.next(byte, state_); });
}

void SpellingForecast::next(std::uint8_t byte, const EntryState& state) {
  const auto& words = state.words();
  // Help the network copy names and etymologies. While reading a new headword we expect it
  // to begin like the one before. Elsewhere words often echo the headword or a foreign word.
  std::array<std::uint32_t, 9> hints{};
  std::size_t n = 0;
  hints[n++] = static_cast<std::uint32_t>(state.place());
  if (state.element() == Element::kHeadword) {
    if (state.isLikePreviousHeadword())
      hints[n++] = kHead + SpellingGuide::letterAt(state.previousHeadword(), state.headwordLength());
  } else {
    if ((state.likeHeadword().record() & 3) != 0)
      hints[n++] = kHead + SpellingGuide::letterAt(state.headword(), state.likeHeadword().position());
    if (state.insideBrackets() && (state.likeForeignWord().record() & 3) != 0)
      hints[n++] =
          kForeign + SpellingGuide::letterAt(state.foreignWord(), state.likeForeignWord().position());
  }
  if (isTag(byte)) hints[n++] = kPart + static_cast<std::uint32_t>(state.partOfSpeech() >> 56);
  if (wasWord_ && words.length() == 0)
    hints[n++] = kWord + static_cast<std::uint32_t>(words.previous(1) >> 51);
  // Short groups of letters and previous continuations help with unfamiliar words.
  const auto tail = state.history().lastBytes();
  hints[n++] = kPair + static_cast<std::uint32_t>(hashOf({tail & 0xFFFF}) >> 53);
  hints[n++] = kTriple + static_cast<std::uint32_t>(hashOf({tail & 0xFFFFFF}) >> 52);
  if (words.length() && words.recentLetter()) {
    const auto age = std::min<std::size_t>(words.recentDistance() / 3, 3);
    hints[n++] = kContinuation + words.recentLetter() + 256 * static_cast<std::uint32_t>(age);
  }
  hints[n++] = kHints + byte;
  bytes_.learn(byte);
  bytes_.advance(std::span(hints).first(n));
  wasWord_ = words.length() > 0;
}

int DictionaryModel::tableBitsOf(std::string_view contextName) const {
  if (contextName.starts_with("role")) return tableBits() - 1;
  if (contextName == "forecast and place" || contextName == "related word") return 17;
  if (std::ranges::find(kFewValues, contextName) != kFewValues.end()) return tableBits() - 4;
  if (std::ranges::find(kSomeValues, contextName) != kSomeValues.end()) return tableBits() - 1;
  if (contextName.starts_with("word + ") || std::ranges::find(kManyValues, contextName) != kManyValues.end())
    return tableBits() + 1;
  return tableBits();
}

std::vector<Context> DictionaryModel::contexts() const {
  std::vector<Context> contexts;
  bindContexts(englishContexts(), state_.words(), contexts);
  bindContexts(entryContexts(), state_, contexts);
  // These contexts are used only while transmitting the headwords themselves.
  std::erase_if(contexts, [](const Context& c) {
    return c.name == "next known word" || c.name == "headword like the one before";
  });
  contexts.push_back({"forecast and place",
                      [this] { return hashOf({bytes_.favorite(), bytes_.confidence(), state_.place()}); }});
  contexts.push_back({"related word", [this] {
                        return hashOf({cooccurrence_.favorite(), cooccurrence_.support(), state_.place()});
                      }});
  const auto& w = state_.words();
  contexts.push_back(
      {"roles of two words", [this, &w] { return hashOf({roles_.recent(2), w.current(), 1}); }, true});
  contexts.push_back(
      {"roles of three words", [this, &w] { return hashOf({roles_.recent(3), w.current(), 2}); }, true});
  contexts.push_back({"role and earlier word",
                      [this, &w] { return hashOf({roles_.role(1), w.previous(2), w.current(), 3}); }, true});
  contexts.push_back({"role and later word",
                      [this, &w] { return hashOf({roles_.role(2), w.previous(1), w.current(), 4}); }, true});
  return contexts;
}

std::vector<Context> DictionaryModel::apmContexts() const {
  const EnglishWords& words = state_.words();
  return {
      {"related word", [this] { return hashOf({cooccurrence_.favorite(), cooccurrence_.support()}); }},
      {"favorite of the word network", [this] { return hashOf({words_.favorite(), words_.confidence()}); }},
      {"favorite of the byte network", [this] { return hashOf({bytes_.favorite(), bytes_.confidence()}); }},
      {"word so far, word before", [&] { return hashOf({words.current(), words.previous(1)}); }},
      {"place, last byte", [&] { return hashOf({state_.place(), state_.history().lastBytes() & 0xFF}); }},
  };
}

std::vector<MixerContext> DictionaryModel::firstLayerMixerContexts() const {
  using Detail = MixerContext::Detail;
  const EnglishWords& words = state_.words();
  return {
      {"role of the last word", WordRoles::kRoles, [this] { return roles_.role(1); }},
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

std::vector<MixerContext> DictionaryModel::secondLayerMixerContexts() const {
  return {
      {"confidence of the word network", 8, [this] { return words_.confidence(); },
       MixerContext::Detail::kBitsSoFar},
      {"confidence of the byte network", 8, [this] { return bytes_.confidence(); },
       MixerContext::Detail::kBitsSoFar},
      {"element, bits so far", kElements + 1, [&] { return static_cast<std::size_t>(state_.element()); },
       MixerContext::Detail::kBitsSoFar},
      {"length of the word", 16, [&] { return std::min<std::size_t>(state_.words().length(), 15); }},
      {"role of the last word", WordRoles::kRoles, [this] { return roles_.role(1); }},
      {"place", EntryState::kPlaces, [&] { return state_.place(); }},
      {"word so far", 4096, [&] { return toBits(state_.words().current(), 12); },
       MixerContext::Detail::kNone},
  };
}

}  // namespace silpack::webster
