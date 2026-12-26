#include "files/samba/markup_state.h"

#include <algorithm>

#include "core/hash.h"

namespace silpack::samba {
namespace {

constexpr std::size_t kMaxOpen = 32;

bool isSpace(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; }

}  // namespace

void MarkupState::reset() { *this = MarkupState(); }

std::uint64_t MarkupState::element(std::size_t level) const {
  return level < open_.size() ? open_[open_.size() - 1 - level].name : 0;
}

void MarkupState::next(std::uint8_t byte) {
  const char c = static_cast<char>(byte);
  sinceBracket_ = hashOf({sinceBracket_, byte});
  ++length_;
  if (!insideTag_) {
    if (c != '<') return;
    insideTag_ = true;
    isNameDone_ = false;
    name_.clear();
    word_ = 0;
    sinceBracket_ = 1;
    length_ = 0;
    return;
  }
  if (quote_ != 0) {
    if (c == quote_) quote_ = 0;
    return;
  }
  if (c == '>') {
    finishTag();
    return;
  }
  if (c == '"') quote_ = c;
  if (isSpace(c)) {
    isNameDone_ = isNameDone_ || !name_.empty();
    word_ = 0;
  } else if (c == '=') {
    attribute_ = word_;
  } else {
    const char lower = c >= 'A' && c <= 'Z' ? static_cast<char>(c | 0x20) : c;
    if (!isNameDone_) name_ += lower;
    word_ = hashOf({word_, static_cast<std::uint8_t>(lower)});
  }
}

void MarkupState::finishTag() {
  std::shift_right(tags_.begin(), tags_.end(), 1);
  tags_[0] = sinceBracket_;
  insideTag_ = false;
  sinceBracket_ = 2;
  length_ = 0;
  if (name_.starts_with('/')) {
    const auto found = std::find_if(open_.rbegin(), open_.rend(), [&](const Element& e) { return e.closing == name_; });
    if (found != open_.rend()) open_.erase(found.base() - 1, open_.end());
  } else if (!name_.starts_with('!')) {
    if (open_.size() == kMaxOpen) open_.erase(open_.begin());
    open_.push_back({"/" + name_, hashText(name_)});
  }
}

}  // namespace silpack::samba
