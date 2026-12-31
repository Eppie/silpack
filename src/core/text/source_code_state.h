#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <unordered_map>
#include <vector>

#include "core/bytes.h"

namespace silpack::text {

// Follows source code, mostly in C: its tokens, brackets and lines. Good guesses are more
// important than getting everything right, so there is no real parser here.
class SourceCodeState {
 public:
  enum class Part { kCode, kDirective, kString, kComment };

  /// `bytes` ends with the byte that came just now.
  void next(const Bytes& bytes);

  Part part() const { return part_; }

  /// Hash of the name, number or operator that we are in the middle of, or else of the
  /// space since the last one.
  std::uint64_t current() const { return token_ != 0 ? token_ : space_; }
  bool insideToken() const { return token_ != 0; }
  std::size_t tokenLength() const { return tokenLength_; }
  /// Hash of a finished token: 1 is the latest. At most kMaxAge.
  std::uint64_t previous(std::size_t age) const { return tokens_[age - 1]; }
  static constexpr std::size_t kMaxAge = 8;
  /// The two tokens that followed the last `count` tokens when those occurred before, as one
  /// number. `count` is 1 or 2.
  std::uint64_t followers(std::size_t count) const { return followers_[count - 1][followerSlots_[count - 1]]; }
  /// The latest tokens reduced to one byte each: the operator itself, or whether it was a
  /// name or a number. The latest is lowest.
  std::uint64_t shape() const { return shape_; }

  /// The bracket around us, 0 if there is none; the name in front of it; and how many
  /// commas came after it.
  char bracket() const { return innermost().kind; }
  std::uint64_t nameOfBracket() const { return innermost().name; }
  std::size_t argument() const { return innermost().commas; }
  std::size_t depth() const { return brackets_.size(); }

  /// Hash of this line so far, and of all of the line before it.
  std::uint64_t line() const { return line_; }
  std::uint64_t previousLine() const { return previousLine_; }
  /// Hash of the first token of this line, or 0 before it ends; and of the line before.
  std::uint64_t firstToken() const { return firstToken_; }
  std::uint64_t previousFirstToken() const { return previousFirstToken_; }
  /// How many columns of space this line starts with, and the one before did.
  std::size_t indent() const { return indent_; }
  std::size_t previousIndent() const { return previousIndent_; }
  bool insideIndent() const { return insideIndent_; }
  /// The last byte of the line before other than space.
  std::uint8_t endOfPreviousLine() const { return endOfPreviousLine_; }

  /// The bytes at this place in the line before: the one right above, then the next one.
  /// 0 beyond its end.
  std::uint8_t above(std::size_t ahead) const { return above_[ahead]; }

  /// What comes next if this line goes on like an earlier one, token by token: the line
  /// before, or the last one with the same first token. If the current token is a different
  /// one, this is what came after it there. 0 if there is nothing to go by.
  struct Expected {
    std::uint8_t byte = 0;
    bool isSameToken = false;
  };
  Expected likePreviousLine() const { return likePreviousLine_; }
  Expected likeSimilarLine() const { return likeSimilarLine_; }

 private:
  struct Bracket {
    char kind = 0;
    std::uint64_t name = 0;
    std::size_t commas = 0;
  };
  const Bracket& innermost() const {
    static constexpr Bracket kNone;
    return brackets_.empty() ? kNone : brackets_.back();
  }

  // Where the tokens of a line are.
  struct Token {
    std::size_t start = 0;
    std::size_t end = 0;
  };
  using Line = std::vector<Token>;

  void finishToken();
  void follow(char c);
  void followPart(char c);
  void followLine(char c);
  Expected expectedLike(const Line& line, const Bytes& bytes) const;

  Part part_ = Part::kCode;
  char quote_ = 0;            // of the string that we are in
  bool isEscaped_ = false;    // by a backslash
  bool isBlock_ = false;      // whether the comment lasts beyond this line
  char last_ = 0;

  std::uint64_t token_ = 0;
  std::size_t tokenLength_ = 0;
  char tokenKind_ = 0;  // as in shape()
  std::uint64_t space_ = 1;
  std::array<std::uint64_t, kMaxAge> tokens_{};
  static constexpr int kFollowerBits = 20;
  std::array<std::vector<std::uint64_t>, 2> followers_ = {std::vector<std::uint64_t>(std::size_t{1} << kFollowerBits),
                                                          std::vector<std::uint64_t>(std::size_t{1} << kFollowerBits)};
  std::array<std::size_t, 2> followerSlots_{};
  std::uint64_t shape_ = 0;
  std::uint64_t latestName_ = 0;

  std::vector<Bracket> brackets_;

  std::uint64_t line_ = 0;
  std::uint64_t previousLine_ = 0;
  std::uint64_t firstToken_ = 0;
  std::uint64_t previousFirstToken_ = 0;
  std::size_t indent_ = 0;
  std::size_t previousIndent_ = 0;
  bool insideIndent_ = true;
  std::uint8_t lastVisible_ = 0;
  std::uint8_t endOfPreviousLine_ = 0;
  std::size_t lineStart_ = 0;
  std::size_t previousLineStart_ = 0;
  std::array<std::uint8_t, 2> above_{};

  std::size_t position_ = 0;  // of the next byte
  Line tokensOfLine_;
  Line tokensOfPreviousLine_;
  std::unordered_map<std::uint64_t, Line> lineByFirstToken_;
  const Line* similarLine_ = nullptr;
  Expected likePreviousLine_;
  Expected likeSimilarLine_;
};

}  // namespace silpack::text
