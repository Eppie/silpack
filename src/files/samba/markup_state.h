#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace silpack::samba {

// Follows SGML and HTML loosely: which tags came, and which elements are open. Names ignore
// case, and tags that are never closed do no harm.
class MarkupState {
 public:
  void next(std::uint8_t byte);
  /// Call when another file begins.
  void reset();

  bool insideTag() const { return insideTag_; }
  bool insideAttribute() const { return quote_ != 0; }
  /// Hash of the tag so far, or of the text since the last one.
  std::uint64_t sinceBracket() const { return sinceBracket_; }
  std::size_t lengthSinceBracket() const { return length_; }
  /// Hash of the name of the attribute that we are in, or of the latest one.
  std::uint64_t attribute() const { return attribute_; }
  /// Hash of a finished tag, with its attributes: 0 is the latest. At most kMaxAge.
  std::uint64_t tag(std::size_t age) const { return tags_[age]; }
  static constexpr std::size_t kMaxAge = 6;

  /// Hash of the name of an open element: 0 is the innermost.
  std::uint64_t element(std::size_t level) const;
  /// In a closing tag, its name so far. Otherwise it does not start with a slash.
  std::string_view name() const { return name_; }
  /// The name of the innermost open element, after a slash.
  std::string_view expectedClosing() const { return open_.empty() ? std::string_view{} : open_.back().closing; }

 private:
  struct Element {
    std::string closing;
    std::uint64_t name = 0;
  };
  void finishTag();

  bool insideTag_ = false;
  char quote_ = 0;
  std::uint64_t sinceBracket_ = 0;
  std::size_t length_ = 0;
  std::string name_;  // in lower case
  bool isNameDone_ = false;
  std::uint64_t word_ = 0;
  std::uint64_t attribute_ = 0;
  std::array<std::uint64_t, kMaxAge> tags_{};
  std::vector<Element> open_;
};

}  // namespace silpack::samba
