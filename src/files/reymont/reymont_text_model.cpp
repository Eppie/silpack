#include "files/reymont/reymont_text_model.h"

#include <algorithm>
#include <array>

#include "core/contexts/english_contexts.h"
#include "core/contexts/plain_text_contexts.h"
#include "core/hash.h"

namespace silpack::reymont {

std::vector<Context> ReymontTextModel::contexts() const {
  std::vector<Context> contexts;
  bindContexts(plainTextContexts(), words_, contexts);
  // The English word tracker can use any alphabet. The first few letters put
  // different inflections of a word together. The last few indicate its case or tense.
  bindContexts(englishContexts().subspan(8), forms_, contexts);
  contexts.push_back(
      {"word, stem before", [this] { return hashOf({forms_.current(), forms_.stem(1), 1}); }, true});
  contexts.push_back({"word, two stems before",
                      [this] { return hashOf({forms_.current(), forms_.stem(1), forms_.stem(2), 2}); },
                      true});
  contexts.push_back(
      {"word, ending before", [this] { return hashOf({forms_.current(), forms_.ending(1), 3}); }, true});
  contexts.push_back({"word, dialogue", [this] { return hashOf({forms_.current(), dialogue_, 4}); }, true});
  contexts.push_back({"word, dialogue, word before",
                      [this] { return hashOf({forms_.current(), forms_.previous(1), dialogue_, 5}); }, true});

  // Inflected forms often have the same last few letters. Use them both
  // alongside the whole preceding word and to predict the current ending.
  contexts.push_back(
      {"word, last two letters before", [this] { return hashOf({forms_.current(), ending_, 6}); }, true});
  contexts.push_back({"word, both last letters before",
                      [this] { return hashOf({forms_.current(), ending_, penultimateEnding_, 7}); }, true});
  contexts.push_back({"last 2 letters, ending before",
                      [this] { return hashOf({history_.lastBytes() & 0xffff, ending_, 8}); }, true});
  contexts.push_back({"last 3 letters, ending before",
                      [this] { return hashOf({history_.lastBytes() & 0xffffff, ending_, 9}); }, true});
  contexts.push_back({"last 2 letters, word before",
                      [this] { return hashOf({history_.lastBytes() & 0xffff, forms_.previous(1), 10}); },
                      true});
  contexts.push_back({"last 3 letters, word before",
                      [this] { return hashOf({history_.lastBytes() & 0xffffff, forms_.previous(1), 11}); },
                      true});
  contexts.push_back({"favorite spelling", [this] { return hashOf({favorite_, certainty_}); }});
  return contexts;
}

void ReymontTextModel::next(std::uint8_t byte) {
  words_.next(true, byte);
  readWord(byte);
  // Three networks read the text, each in its own way.
  const auto withWords = [&] {
    advance(byte, words_,
            hashOf({static_cast<std::uint8_t>(words_.punctuation()),
                    std::min<std::size_t>(words_.letters().size(), 15), dialogue_}));
  };
  // Repeated short passages teach this second byte model the spelling
  // of inflected words without the word hints of the first model.
  const auto withRepeats = [&] {
    review_.learn(byte);
    const std::array<std::uint32_t, 1> tokens{byte};
    review_.advance(tokens);
  };
  const auto spelling = [&] { spellings_.next(byte, prefix_, hints_); };
  assistants_[0].together(withWords, [&] { assistants_[1].together(withRepeats, spelling); });

  const auto p = spellings_.probabilities();
  const auto best = std::max_element(p.begin(), p.end());
  favorite_ = static_cast<std::size_t>(best - p.begin());
  certainty_ = std::min<std::size_t>(7, static_cast<std::size_t>(*best * 8));
  recall(byte);
}

// Compare the spelling forecast with actual continuations of similar
// prefixes. Endings group words by grammatical role, stems by meaning.
void ReymontTextModel::recall(std::uint8_t byte) {
  if (!clues_.empty()) historyModel_.update(byte);
  clues_.clear();
  const auto note = [&](std::uint64_t clue) { clues_.push_back(hashOf({clue, clues_.size()})); };
  const auto prefix = forms_.current();
  const auto tail = history_.lastBytes();
  for (std::size_t n = 1; n <= 7; ++n) note(tail & ((std::uint64_t{1} << (8 * n)) - 1));
  note(tail);
  note(prefix);
  note(hashOf({prefix, dialogue_}));
  note(hashOf({prefix, forms_.punctuation()}));
  note(hashOf({prefix, forms_.previous(1), forms_.previous(2)}));
  note(hashOf({prefix, forms_.ending(1), forms_.ending(2)}));
  note(hashOf({prefix, ending_, penultimateEnding_}));
  note(hashOf({prefix, ending_}));
  note(hashOf({prefix, penultimateEnding_}));
  for (std::size_t i = 1; i <= 5; ++i) {
    note(hashOf({prefix, forms_.previous(i)}));
    note(hashOf({prefix, forms_.stem(i)}));
    note(hashOf({prefix, forms_.ending(i)}));
    note(hashOf({prefix, forms_.ending(i), ending_}));
    note(hashOf({tail & 65535, forms_.ending(i)}));
    note(hashOf({tail & 16777215, forms_.previous(i)}));
  }
  historyModel_.begin(clues_, review_.probabilities());
}

void ReymontTextModel::readWord(std::uint8_t byte) {
  hints_.clear();
  const auto lower = static_cast<std::uint8_t>(byte | 0x20);
  if ((lower >= 'a' && lower <= 'z') || byte >= 128) {
    recent_.letter(lower, byte != lower);
    forms_.letter(lower);
    prefix_ = forms_.current();
  } else {
    recent_.separator(forms_.letters(), forms_.current(), dialogue_);
    if (byte == '{') dialogue_ = !dialogue_;  // the font's long dash
    if (byte == '\n') dialogue_ = false;
    const bool word = forms_.length() != 0;
    if (word) {
      penultimateEnding_ = ending_;
      const auto& letters = forms_.letters();
      ending_ = static_cast<std::uint8_t>(letters.back());
      if (letters.size() > 1) ending_ += 256u * static_cast<std::uint8_t>(letters[letters.size() - 2]);
    }
    forms_.separator(byte);
    prefix_ = 0;
    hints_.push_back(byte);
    if (word) {
      ++sinceSpeech_;
      hints_.push_back(kTail + static_cast<std::uint32_t>(hashOf({ending_}) >> 53));
      hints_.push_back(kWord + static_cast<std::uint32_t>(forms_.previous(1) >> 50));
      hints_.push_back(kEnding + static_cast<std::uint32_t>(forms_.ending(1) >> 52));
      if (forms_.lengthOf(1) > 5) hints_.push_back(kStem + static_cast<std::uint32_t>(forms_.stem(1) >> 51));
    }
    if (byte == '{' || byte == '\n') sinceSpeech_ = 0;
    hints_.push_back(kStyle + 8u * dialogue_ +
                     static_cast<std::uint32_t>(std::min<std::size_t>(sinceSpeech_, 7)));
  }
}

std::vector<Context> ReymontTextModel::apmContexts() const {
  const WordState& words = words_;
  auto contexts = textApmContexts(words,
                                  {"setting and last byte", [&] {
                                     return hashOf({static_cast<std::uint8_t>(words.punctuation()),
                                                    std::min<std::size_t>(words.letters().size(), 15),
                                                    history_.lastBytes() & 255});
                                   }});
  contexts.push_back({"expected spelling", [this] { return hashOf({favorite_, certainty_}); }});
  return contexts;
}

std::vector<MixerContext> ReymontTextModel::firstLayerMixerContexts() const {
  return {
      {"dialogue", 16, [this] { return 8u * dialogue_ + std::min<std::size_t>(sinceSpeech_, 7); },
       MixerContext::Detail::kBitsSoFar},
      {"ending of last word", 2048, [this] { return forms_.ending(1) >> 53; }, MixerContext::Detail::kNone},
      {"last word", 2048, [&] { return words_.previous(1) >> 53; }, MixerContext::Detail::kNone},
      {"word so far", 4096, [&] { return words_.current() >> 52; }, MixerContext::Detail::kNone},
      {"letter before", 256, [this] { return ending_ & 255u; }, MixerContext::Detail::kNone},
      {"length and preceding length", 128,
       [&] {
         return std::min<std::size_t>(words_.letters().size(), 15) * 8 +
                std::min<std::size_t>(words_.previousLetters().size(), 7);
       }},
      {"punctuation", 256, [&] { return static_cast<std::uint8_t>(words_.punctuation()); }},
  };
}

std::vector<MixerContext> ReymontTextModel::secondLayerMixerContexts() const {
  return {
      {"word so far", 4096, [&] { return words_.current() >> 52; }, MixerContext::Detail::kNone},
      {"spelling confidence", 8, [this] { return certainty_; }, MixerContext::Detail::kBitsSoFar},
      {"length", 16, [&] { return std::min<std::size_t>(words_.letters().size(), 15); }},
  };
}

}  // namespace silpack::reymont
