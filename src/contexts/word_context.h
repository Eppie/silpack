#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>

#include "context.h"
#include "contexts/xml_state.h"

namespace xmlpack {

// The letters of the current word so far, plus up to two words before it. Only has an
// opinion in the text between tags.
//
// Words ignore case, and whatever separates them is skipped, tags included. So the
// words before a line break are still known on the next line, where the last few bytes
// are only markup.
class WordContext final : public Context {
 public:
  static constexpr std::size_t kMaxPreviousWords = 2;

  /// `previousWords` must be at most kMaxPreviousWords.
  explicit WordContext(std::size_t previousWords) : previousWords_(previousWords) {}

  std::optional<std::uint64_t> next(std::uint8_t byte) override;

 private:
  void finishWord();

  std::size_t previousWords_;
  XmlState xml_;
  std::uint64_t word_ = 0;  // hash of the letters so far, 0 between words
  std::array<std::uint64_t, kMaxPreviousWords> finishedWords_{};  // latest first
  char separator_ = ' ';  // the last byte between words; tags and line breaks count as spaces
};

}  // namespace xmlpack
