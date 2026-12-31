#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

#include "core/file_model.h"
#include "core/hash.h"
#include "files/webster/entry_contexts.h"
#include "files/webster/dictionary_forecast.h"
#include "files/webster/heading_order.h"
#include "files/webster/headword_forecast.h"

namespace silpack::webster {

// Reading just the headwords in dictionary order. There are no definitions
// to learn from here. Look for shared beginnings, endings and repeated forms.
class HeadingModel final : public FileModel {
 public:
  explicit HeadingModel(const History& h) : FileModel(h), state_(h, &knownWords_) {}
  void next(std::uint8_t byte) override {
    state_.next(byte);
    heads_.next(byte, state_);
    letters_.next(byte, state_);
  }
  std::size_t byteForecasts() const override { return 2; }
  std::span<const float> byteForecast(std::size_t which) const override {
    return which ? heads_.probabilities() : letters_.probabilities();
  }
  // Before a difference, the next letter can simply repeat its neighbor's.
  // Thereafter spelling matters more than ordering. Distinguish short
  // prefixes and an exhausted neighbor in the final correction.
  bool calibrate() const override { return true; }
  std::size_t predictionRole() const override {
    if (state_.element() != Element::kHeadword) return 8;
    const auto n = state_.headwordLength();
    if (n == 0) return 1;
    if (state_.isLikePreviousHeadword()) {
      if (n >= state_.previousHeadword().size()) return 2;
      return n < 3 ? 3 : 4;
    }
    return n < 4 ? 5 : n < 7 ? 6 : 7;
  }
  void prepare(HeadingOrder& order) const {
    const auto previous = state_.previousHeadword();
    const auto n = state_.headwordLength();
    const auto before = n < previous.size() ? static_cast<std::uint8_t>(previous[n])
                                           : closingTag(Element::kHeadword);
    order.begin(before, state_.isLikePreviousHeadword(), n == 0, static_cast<unsigned>(predictionRole()));
  }
  int tableBits() const override { return 18; }
  std::size_t tableWays() const override { return 4; }
  std::vector<Context> contexts() const override {
    std::vector<Context> out;
    for (const auto& c : entryContexts()) {
      if (c.name == "headword like the one before" || c.name == "2 tags" || c.name == "place, word" ||
          c.name == "next known word")
        out.push_back({c.name, [this, value = c.value]() { return value(state_); }, c.ignoresCase});
    }
    const auto prior = [this](std::size_t n) {
      const auto last = state_.previousHeadword();
      return hashText(last.substr(std::min(state_.headwordLength(), last.size()), n));
    };
    out.push_back({"previous tail", [this, prior]() {
                     return hashOf(
                         {prior(2), state_.isLikePreviousHeadword(), state_.history().lastBytes() & 0xff});
                   }});
    out.push_back({"previous spelling",
                   [this, prior]() { return hashOf({prior(2), state_.isLikePreviousHeadword()}); }});
    out.push_back(
        {"previous suffix", [this, prior]() { return hashOf({prior(5), state_.isLikePreviousHeadword()}); }});
    return out;
  }
  std::vector<MixerContext> firstLayerMixerContexts() const override {
    return {prefix(),
            {"following", 256,
             [this] { return SpellingGuide::letterAt(state_.previousHeadword(), state_.headwordLength()); }},
            {"next letter", 256, [this] { return letters_.favorite(); }},
            {"previous", 1024, [this] { return state_.history().lastBytes() & 1023; },
             MixerContext::Detail::kNone}};
  }
  std::vector<MixerContext> secondLayerMixerContexts() const override { return {prefix()}; }
  std::uint64_t currentUnit() const override { return state_.words().current(); }

 private:
  MixerContext prefix() const {
    return {"prefix", 32, [this] {
              return std::min<std::size_t>(state_.headwordLength(), 15) * 2 + state_.isLikePreviousHeadword();
            }};
  }
  WordList knownWords_;
  EntryState state_;
  HeadwordForecast heads_;
  DictionaryForecast<SpellingForecast> letters_{80};
};

}  // namespace silpack::webster
