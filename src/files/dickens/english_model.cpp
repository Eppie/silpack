#include "files/dickens/english_model.h"

#include <algorithm>
#include <array>
#include <exception>

#include "core/contexts/plain_text_contexts.h"
#include "core/hash.h"
#include "files/dickens/word_codes.h"

namespace silpack::dickens {
namespace {

/// 0 for a letter, then space, line break, quote, and anything else.
std::size_t kindOf(std::uint8_t c) {
  if (c >= 128 || ((c | 0x20) >= 'a' && (c | 0x20) <= 'z')) return 0;
  if (c == ' ') return 1;
  if (c == '\n') return 2;
  if (c == '\'' || c == '"') return 3;
  return 4;
}

constexpr std::size_t kWordBuckets = 1024;

using Hash = std::optional<std::uint64_t>;
using std::uint64_t;
using English = ContextOf<EnglishState>;

constexpr bool kIgnoreCase = true;

uint64_t sentencePosition(const EnglishState& s) { return std::min<uint64_t>(s.wordsInSentence(), 4); }

constexpr std::array kContexts = {
    English{"word, follower of 1 word",
            [](const EnglishState& s) -> Hash { return hashOf({s.current(), s.followerOfOne(), 1}); },
            kIgnoreCase},
    English{"word, follower of 2 words",
            [](const EnglishState& s) -> Hash { return hashOf({s.current(), s.followerOfTwo(), 2}); },
            kIgnoreCase},
    English{"word, word before, gap",
            [](const EnglishState& s) -> Hash { return hashOf({s.current(), s.word(1), s.gap(), 3}); },
            kIgnoreCase},
    English{"word, sentence, quotes",
            [](const EnglishState& s) -> Hash {
              return hashOf({s.current(), sentencePosition(s), s.quotes(), 4});
            },
            kIgnoreCase},
    English{"word, 6 words before",
            [](const EnglishState& s) -> Hash {
              uint64_t hash = s.current();
              for (std::size_t age = 1; age <= 6; ++age) hash = hashOf({hash, s.word(age)});
              return hash;
            },
            kIgnoreCase},
    English{"word, capitals",
            [](const EnglishState& s) -> Hash { return hashOf({s.current(), s.capitals() & 3, s.gap(), 6}); },
            kIgnoreCase},
    English{"word, 2nd to 4th before",
            [](const EnglishState& s) -> Hash {
              return hashOf({s.current(), s.word(2), s.word(3), s.word(4), 7});
            },
            kIgnoreCase},
    English{"last byte, quotes, sentence",
            [](const EnglishState& s) -> Hash {
              return hashOf({s.lastByte(), s.quotes(), sentencePosition(s), s.letters(), 8});
            }},

    // The classes of words, as encodeWords() codes them.
    English{"word, 2 classes",
            [](const EnglishState& s) -> Hash {
              return hashOf({s.current(), s.wordClass(1), s.wordClass(2), 9});
            }},
    English{"word, 3 classes",
            [](const EnglishState& s) -> Hash {
              return hashOf({s.current(), s.wordClass(1), s.wordClass(2), s.wordClass(3), 10});
            }},
    English{
        "word, class, 2nd word before",
        [](const EnglishState& s) -> Hash { return hashOf({s.current(), s.wordClass(1), s.word(2), 11}); }},
    English{"word, word before, 2 classes before that",
            [](const EnglishState& s) -> Hash {
              return hashOf({s.current(), s.word(1), s.wordClass(2), s.wordClass(3), 12});
            }},
    English{"word, 5 classes",
            [](const EnglishState& s) -> Hash {
              uint64_t hash = s.current();
              for (std::size_t age = 1; age <= 5; ++age) hash = hashOf({hash, s.wordClass(age)});
              return hashOf({hash, 13});
            }},

    // Spelling of a new word, whatever its class.
    English{"spelling so far",
            [](const EnglishState& s) -> Hash {
              if (s.spelled() == 0) return std::nullopt;
              return hashOf({s.spelling(), 14});
            }},
    English{"last 2 letters, length",
            [](const EnglishState& s) -> Hash {
              if (s.spelled() == 0) return std::nullopt;
              return hashOf({s.lastLetters() & 0xFFFF, std::min<uint64_t>(s.spelled(), 8), 15});
            }},
    English{"last 3 letters, class",
            [](const EnglishState& s) -> Hash {
              if (s.spelled() == 0) return std::nullopt;
              return hashOf({s.lastLetters(), s.currentClass(), 16});
            }},
};

}  // namespace

EnglishModel::EnglishModel(const History& history)
    : FileModel(history),
      bytes_({.tokenCount = 0, .hiddenSize = 96, .bpttWindow = 64, .outputLearningRate = 0.05f}) {
  next('\n');
}

void EnglishModel::next(std::uint8_t byte) {
  words_.next(true, byte);
  english_.next(byte);
  // Both word readers validate item numbers. Propagate errors on the caller's thread.
#if defined(__cpp_exceptions)
  std::exception_ptr failure;
#endif
  extraAssistant_.together(
      [&] {
#if defined(__cpp_exceptions)
        try {
#endif
          extra_.next(byte);
#if defined(__cpp_exceptions)
        } catch (...) {
          failure = std::current_exception();
        }
#endif
      },
      [&] { assistant_.together([&] { bytes_.next(byte); }, [&] { wordForecast_.next(byte); }); });
#if defined(__cpp_exceptions)
  if (failure) std::rethrow_exception(failure);
#endif
  if (active_) recall_.update(byte);
  // At the start of a word, adjust the class forecast with actual continuations.
  active_ = byte == ' ' || byte == kCapital;
  if (!active_) return;
  clues_.clear();
  const auto& e = english_;
  const auto remember = [&](std::uint64_t context) { clues_.push_back(hashOf({context, clues_.size()})); };
  std::uint64_t words = 0, classes = 0;
  for (std::size_t i = 1; i <= 6; ++i) {
    words = hashOf({words, e.word(i)});
    classes = hashOf({classes, e.wordClass(i)});
    remember(words);
    remember(classes);
    remember(hashOf({e.current(), words}));
    remember(hashOf({e.current(), classes}));
    remember(hashOf({e.word(i), e.word(1)}));
    remember(hashOf({e.word(i), e.wordClass(1)}));
    remember(hashOf({e.wordClass(i), e.wordClass(1)}));
    remember(e.word(i));
    remember(hashOf({e.word(i), e.wordClass(2), e.wordClass(1)}));
  }
  remember(hashOf({e.word(1), e.word(2), e.quotes()}));
  remember(hashOf({e.word(1), e.quotes()}));
  remember(hashOf({e.wordClass(1), e.quotes()}));
  remember(hashOf({e.wordClass(1), e.wordClass(2), e.quotes()}));
  remember(hashOf({e.wordClass(1), e.wordClass(2), e.word(3), e.quotes()}));
  remember(hashOf({e.wordClass(1), e.word(2), e.quotes()}));
  remember(hashOf({e.current(), e.quotes(), std::min<std::size_t>(10, e.wordsInSentence())}));
  recall_.begin(clues_, wordForecast_.probabilities());
}

Array<Context> EnglishModel::contexts() const {
  Array<Context> contexts;
  bindContexts(plainTextContexts(), words_, contexts);
  bindContexts<EnglishState>(kContexts, english_, contexts);
  // What the word network expects, for the contexts to learn how right it is.
  const WordForecast& forecast = wordForecast_;
  contexts.push_back(
      {"favorite of the forecast", [&] { return hashOf({forecast.favorite(), forecast.sureness(), 17}); }});
  contexts.push_back({"favorite of the forecast, class before", [&] {
                        return hashOf({forecast.favorite(), forecast.sureness(), english_.wordClass(1), 18});
                      }});
  return contexts;
}

FileModel::LearningRates EnglishModel::learningRates() const {
  // A long, even text: the mixers can settle down.
  return {.first = 0.0015f,
          .firstLate = 0.0002f,
          .firstHalfway = 1500000.0f,
          .second = 0.0015f,
          .firstSetLate = 0.25f,
          .firstSetHalfway = 100000.0f,
          .apmRate = 0.01f,
          .feedbackFraction = 0.5f};
}

Array<Context> EnglishModel::apmContexts() const {
  const WordForecast& forecast = wordForecast_;
  Array<Context> contexts = {
      {"word so far, word before", [&] { return hashOf({english_.current(), english_.word(1)}); }},
      {"class before, last byte",
       [&] { return hashOf({english_.wordClass(1), english_.lastByte(), english_.letters() > 0}); }},
      {"favorite of the forecast", [&] { return hashOf({forecast.favorite(), forecast.sureness()}); }},
  };
  contexts.push_back({"favorite of the byte network", [&] {
                        const std::span<const float> probabilities = bytes_.probabilities();
                        const auto best = std::max_element(probabilities.begin(), probabilities.end());
                        const auto sureness =
                            std::min(static_cast<std::uint64_t>(*best * 8.0f), std::uint64_t{7});
                        return hashOf({static_cast<std::uint64_t>(best - probabilities.begin()), sureness});
                      }});
  return contexts;
}

std::size_t EnglishModel::situation() const {
  return std::min<std::size_t>(english_.letters(), 7) * 5 + kindOf(english_.lastByte());
}

Array<MixerContext> EnglishModel::firstLayerMixerContexts() const {
  return {
      {"letters, last byte", kSituations, [this] { return situation(); }, MixerContext::Detail::kBitsSoFar},
      {"quotes, sentence", 4 * 5 * 2,
       [this] {
         return (english_.quotes() * 5 + std::min<std::size_t>(english_.wordsInSentence(), 4)) * 2 +
                (english_.capitals() & 1);
       }},
      {"word before", kWordBuckets,
       [this] { return static_cast<std::size_t>(english_.word(1) % kWordBuckets); }},
  };
}

Array<MixerContext> EnglishModel::secondLayerMixerContexts() const {
  return {
      {"letters, last byte", kSituations, [this] { return situation(); }},
      {"word so far", 4096, [this] { return static_cast<std::size_t>(english_.current() >> 52); },
       MixerContext::Detail::kNone},
      {"sureness of the word forecast", 8, [this] { return wordForecast_.sureness(); },
       MixerContext::Detail::kBitsSoFar},
      {"class before", 128, [this] { return static_cast<std::size_t>(english_.wordClass(1) & 127); }},
  };
}

}  // namespace silpack::dickens
