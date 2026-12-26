#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "core/hash.h"

namespace silpack::xml {

// Follows the XML byte by byte and keeps what the XML contexts need to know. It is a
// loose parser: odd input makes for worse predictions, never for errors.
//
// A "value" is the text between two tags or a quoted attribute value. A "field" is the
// place a value appears in, such as "text of <HITS>" or "id attribute of <var>". Names
// are kept as hashes.
class XmlState {
 public:
  XmlState();

  void next(std::uint8_t byte);

  // Structure.

  /// An open element: 0 is the innermost, 1 its parent, and so on.
  std::uint64_t openElement(std::size_t level) const {
    return level < openElements_.size() ? openElements_[openElements_.size() - 1 - level].hash : 0;
  }
  /// A finished tag: 0 is the latest. Opening and closing tags differ.
  std::uint64_t recentTag(std::size_t age) const { return recentTags_[age]; }
  /// Hash of everything since the last '<' or '>'.
  std::uint64_t sinceBracket() const { return sinceBracket_; }

  /// The name in the closing tag being read, as far as it goes, or nothing if the current
  /// position is not inside a closing tag.
  std::optional<std::string_view> closingName() const;
  /// The name of the innermost open element, which is what a closing tag should say.
  std::string_view openElementName() const {
    return openElements_.empty() ? std::string_view{} : openElements_.back().name;
  }

  // The current value. The rest is only meaningful when insideValue() is true.

  bool insideValue() const { return mode_ != Mode::kTag; }
  bool insideText() const { return mode_ == Mode::kText; }
  bool insideAttribute() const { return mode_ == Mode::kAttribute; }
  std::uint64_t field() const { return field_; }
  /// The part of the value seen so far.
  const std::string& value() const { return value_; }
  std::size_t valueLength() const { return value_.size(); }
  std::uint64_t valueHash() const { return valueHash_; }
  /// The byte that ends the value.
  char terminator() const { return insideAttribute() ? quote_ : '<'; }

  // Earlier values.

  /// Distinct earlier values of this field, latest first.
  const std::deque<std::string>& earlierValues() const { return *earlierValues_; }
  /// The last non-blank value before this one, in any field.
  const std::string& precedingValue() const { return precedingValue_; }
  /// What this element held the last time the same baseball player came up, or null.
  /// stats1.xml and stats2.xml list the same players with mostly the same statistics.
  const std::string* samePlayerValue() const;

  static constexpr std::size_t kRecentTags = 8;

 private:
  enum class Mode { kText, kTag, kAttribute };

  struct Element {
    std::string name;
    std::uint64_t hash;
  };

  void finishTag();
  void beginValue(Mode mode, std::uint64_t field);
  void finishValue();

  Mode mode_ = Mode::kText;
  std::vector<Element> openElements_;
  std::uint64_t recentTags_[kRecentTags] = {};
  std::uint64_t sinceBracket_ = 0;
  std::string tag_;  // the tag being read, without brackets or attribute values
  char quote_ = 0;

  std::uint64_t field_ = 0;
  std::string value_;
  std::uint64_t valueHash_ = 0;
  std::string precedingValue_;
  std::unordered_map<std::uint64_t, std::deque<std::string>> valuesByField_;
  std::deque<std::string>* earlierValues_ = nullptr;  // the entry for field_

  std::uint64_t player_ = 0;
  std::unordered_map<std::uint64_t, std::string> valuesByPlayer_;
};

/// `text` without surrounding whitespace.
std::string_view trimmed(std::string_view text);

}  // namespace silpack::xml
