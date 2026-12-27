#include "files/dickens/english_model.h"

#include <algorithm>

#include "core/contexts/text_contexts.h"
#include "core/hash.h"
#include "files/dickens/english_contexts.h"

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

}  // namespace

EnglishModel::EnglishModel(const History& history)
    : FileModel(history), bytes_({.tokens = 256, .cells = 128, .horizon = 16, .outputRate = 0.05f}) {
  next('\n');
}

void EnglishModel::next(std::uint8_t byte) {
  words_.next(true, byte);
  english_.next(byte);
  wordForecast_.next(byte);
  bytes_.next(byte);
}

std::vector<Context> EnglishModel::contexts() const {
  std::vector<Context> contexts;
  bindContexts(textContexts(), words_, contexts);
  bindContexts(englishContexts(), english_, contexts);
  // What the word network expects, for the contexts to learn how right it is.
  const WordForecast& forecast = wordForecast_;
  contexts.push_back({"favorite of the forecast", [&] { return hashOf({forecast.favorite(), forecast.sureness(), 17}); }});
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
          .refiner = 0.01f};
}

std::vector<Context> EnglishModel::refinerContexts() const {
  const WordForecast& forecast = wordForecast_;
  return {
      {"word so far, word before", [&] { return hashOf({english_.current(), english_.word(1)}); }},
      {"class before, last byte",
       [&] { return hashOf({english_.wordClass(1), english_.lastByte(), english_.letters() > 0}); }},
      {"favorite of the forecast", [&] { return hashOf({forecast.favorite(), forecast.sureness()}); }},
  };
}

std::size_t EnglishModel::situation() const {
  return std::min<std::size_t>(english_.letters(), 7) * 5 + kindOf(english_.lastByte());
}

std::vector<Aspect> EnglishModel::aspects() const {
  return {
      {"letters, last byte", kSituations, [this] { return situation(); }, Aspect::Detail::kBitsSoFar},
      {"quotes, sentence", 4 * 5 * 2,
       [this] {
         return (english_.quotes() * 5 + std::min<std::size_t>(english_.wordsInSentence(), 4)) * 2 +
                (english_.capitals() & 1);
       }},
      {"word before", kWordBuckets, [this] { return static_cast<std::size_t>(english_.word(1) % kWordBuckets); }},
  };
}

std::vector<Aspect> EnglishModel::mainAspects() const {
  return {{"letters, last byte", kSituations, [this] { return situation(); }}};
}

}  // namespace silpack::dickens
