#include "core/text/source_code_state.h"

#include <algorithm>
#include <string_view>
#include <utility>

#include "core/hash.h"

namespace silpack::text {
namespace {

bool isNameCharacter(char c) {
  return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
}
bool isSpace(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f'; }
/// Whether an operator can have more than one of these characters, such as -> or ==.
bool canJoin(char c) { return std::string_view("+-*/%=<>!&|^#").find(c) != std::string_view::npos; }

constexpr char kName = 'a';
constexpr char kNumber = '0';
constexpr std::size_t kMaxDepth = 64;

}  // namespace

void SourceCodeState::next(const Bytes& bytes) {
  const char c = static_cast<char>(bytes.back());
  position_ = bytes.size();
  followPart(c);
  follow(c);
  followLine(c);
  if (c == '\n') {
    previousLineStart_ = lineStart_;
    lineStart_ = bytes.size();
  }
  const std::size_t column = bytes.size() - lineStart_;
  bool ended = false;
  for (std::size_t i = 0; i < above_.size(); ++i) {
    const std::size_t place = previousLineStart_ + column + i;
    ended = ended || place >= lineStart_;
    above_[i] = ended ? std::uint8_t{0} : bytes[place];
  }
  last_ = c;
  likePreviousLine_ = expectedLike(tokensOfPreviousLine_, bytes);
  likeSimilarLine_ = similarLine_ ? expectedLike(*similarLine_, bytes) : Expected{};
}

SourceCodeState::Expected SourceCodeState::expectedLike(const Line& line, const Bytes& bytes) const {
  const std::size_t index = tokensOfLine_.size();
  if (!insideToken()) {
    if (index == 0 || index > line.size()) return {};
    const std::size_t place = line[index - 1].end + (position_ - tokensOfLine_[index - 1].end);
    return {bytes[place], index < line.size() && place <= line[index].start};
  }
  if (index >= line.size()) return {};
  const auto [start, end] = line[index];
  const auto begin = bytes.begin() + static_cast<std::ptrdiff_t>(start);
  const bool isSame = tokenLength_ <= end - start &&
                      std::equal(begin, begin + static_cast<std::ptrdiff_t>(tokenLength_),
                                 bytes.end() - static_cast<std::ptrdiff_t>(tokenLength_));
  return {bytes[isSame ? start + tokenLength_ : end], isSame};
}

void SourceCodeState::followPart(char c) {
  switch (part_) {
    case Part::kCode:
    case Part::kDirective:
      if (last_ == '/' && c == '*') {
        part_ = Part::kComment;
        isBlock_ = true;
      } else if (last_ == '/' && c == '/') {
        part_ = Part::kComment;
        isBlock_ = false;
      } else if (c == '"' || (c == '\'' && !isNameCharacter(last_))) {
        part_ = Part::kString;
        quote_ = c;
        isEscaped_ = false;
      } else if (c == '#' && insideIndent_) {
        part_ = Part::kDirective;
      } else if (c == '\n' && last_ != '\\') {
        part_ = Part::kCode;
      }
      break;
    case Part::kString:
      if (c == '\n' || (c == quote_ && !isEscaped_)) part_ = Part::kCode;
      isEscaped_ = c == '\\' && !isEscaped_;
      break;
    case Part::kComment:
      if (isBlock_ ? last_ == '*' && c == '/' : c == '\n') part_ = Part::kCode;
      break;
  }
}

void SourceCodeState::finishToken() {
  if (token_ == 0) return;
  std::shift_right(tokens_.begin(), tokens_.end(), 1);
  tokens_[0] = token_;
  for (std::size_t i = 0; i < followers_.size(); ++i) {
    std::uint64_t& followers = followers_[i][followerSlots_[i]];
    followers = followers << 32 | (token_ & 0xFFFFFFFF);
    followerSlots_[i] = (i == 0 ? token_ : hashOf({token_, tokens_[1]})) >> (64 - kFollowerBits);
  }
  shape_ = shape_ << 8 | static_cast<std::uint8_t>(tokenKind_);
  if (tokenKind_ == kName) latestName_ = token_;
  if (firstToken_ == 0) {
    firstToken_ = token_;
    const auto similar = lineByFirstToken_.find(firstToken_);
    similarLine_ = similar == lineByFirstToken_.end() ? nullptr : &similar->second;
  }
  tokensOfLine_.push_back({position_ - 1 - tokenLength_, position_ - 1});
  token_ = 0;
  tokenLength_ = 0;
  space_ = 1;
}

void SourceCodeState::follow(char c) {
  if (isSpace(c)) {
    finishToken();
    space_ = hashOf({space_, static_cast<std::uint8_t>(c)});
    return;
  }
  const bool isName = isNameCharacter(c);
  const bool goesOn = token_ != 0 && (isName ? tokenKind_ == kName || tokenKind_ == kNumber
                                             : canJoin(c) && canJoin(last_) && tokenLength_ < 3);
  if (!goesOn) {
    finishToken();
    tokenKind_ = !isName ? c : c >= '0' && c <= '9' ? kNumber : kName;
  }
  token_ = hashOf({token_, static_cast<std::uint8_t>(c)});
  ++tokenLength_;

  if (part_ == Part::kComment || part_ == Part::kString) return;
  if (c == '(' || c == '[' || c == '{') {
    if (brackets_.size() == kMaxDepth) brackets_.clear();
    brackets_.push_back({c, shape_ % 256 == kName ? tokens_[0] : 0, 0});
  } else if (c == ')' || c == ']' || c == '}') {
    // One in the first column ends a function, whatever we may have missed.
    if (c == '}' && insideIndent_ && indent_ == 0) brackets_.clear();
    if (!brackets_.empty()) brackets_.pop_back();
  } else if (c == ',' && !brackets_.empty()) {
    ++brackets_.back().commas;
  } else if (c == ';' && !brackets_.empty()) {
    brackets_.back().commas = 0;
  }
}

void SourceCodeState::followLine(char c) {
  if (c == '\n') {
    previousLine_ = line_;
    line_ = 0;
    if (!tokensOfLine_.empty()) {
      tokensOfPreviousLine_ = tokensOfLine_;
      lineByFirstToken_[firstToken_] = std::move(tokensOfLine_);
    }
    tokensOfLine_.clear();
    similarLine_ = nullptr;
    previousFirstToken_ = firstToken_;
    firstToken_ = 0;
    if (!insideIndent_) previousIndent_ = indent_;  // skip empty lines
    indent_ = 0;
    insideIndent_ = true;
    endOfPreviousLine_ = lastVisible_;
    return;
  }
  line_ = hashOf({line_, static_cast<std::uint8_t>(c)});
  if (!isSpace(c)) {
    insideIndent_ = false;
    lastVisible_ = static_cast<std::uint8_t>(c);
  } else if (insideIndent_) {
    indent_ = c == '\t' ? (indent_ / 8 + 1) * 8 : indent_ + 1;
  }
}

}  // namespace silpack::text
