#include "files/reymont/text_model.h"

#include <algorithm>

#include "core/contexts/text_contexts.h"
#include "core/hash.h"

namespace silpack::reymont {

std::vector<Context> TextModel::contexts() const {
  std::vector<Context> contexts;
  bindContexts(textContexts(), words_, contexts);
  return contexts;
}

void TextModel::next(std::uint8_t byte) {
  words_.next(true, byte);
  const WordState& words = words_;
  advance(byte, words,
          hashOf({static_cast<std::uint8_t>(words.punctuation()),
                  std::min<std::size_t>(words.letters().size(), 15)}));
}

std::vector<Context> TextModel::refinerContexts() const {
  const WordState& words = words_;
  return refiners(words, {"setting and last byte", [&] {
                            return hashOf({static_cast<std::uint8_t>(words.punctuation()),
                                           std::min<std::size_t>(words.letters().size(), 15),
                                           history_.lastBytes() & 255});
                          }});
}

std::vector<Aspect> TextModel::aspects() const {
  return {
      {"last word", 2048, [&] { return words_.previous(1) >> 53; }, Aspect::Detail::kNone},
      {"word so far", 4096, [&] { return words_.current() >> 52; }, Aspect::Detail::kNone},
      {"length and preceding length", 128,
       [&] {
         return std::min<std::size_t>(words_.letters().size(), 15) * 8 +
                std::min<std::size_t>(words_.previousLetters().size(), 7);
       }},
      {"punctuation", 256, [&] { return static_cast<std::uint8_t>(words_.punctuation()); }},
  };
}

std::vector<Aspect> TextModel::mainAspects() const {
  return {
      {"word so far", 4096, [&] { return words_.current() >> 52; }, Aspect::Detail::kNone},
      {"length", 16, [&] { return std::min<std::size_t>(words_.letters().size(), 15); }},
  };
}

}  // namespace silpack::reymont
