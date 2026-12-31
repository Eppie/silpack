#include "files/xml/xml_state.h"

#include <algorithm>
#include <string_view>

namespace silpack::xml {
namespace {

constexpr std::size_t kValuesPerField = 16;
constexpr std::string_view kWhitespace = " \t\r\n";

const std::uint64_t kSurname = hashText("SURNAME");
const std::uint64_t kGivenName = hashText("GIVEN_NAME");

}  // namespace

std::string_view trimmed(std::string_view text) {
  const std::size_t first = text.find_first_not_of(kWhitespace);
  if (first == std::string_view::npos) return {};
  return text.substr(first, text.find_last_not_of(kWhitespace) - first + 1);
}

XmlState::XmlState() { beginValue(Mode::kText, 0); }

void XmlState::next(std::uint8_t byte) {
  const char c = static_cast<char>(byte);
  sinceBracket_ = hashOf({sinceBracket_, byte});

  if (c == '<') {  // never legal inside a value, so always a new tag
    if (insideValue()) finishValue();
    mode_ = Mode::kTag;
    tag_.clear();
    sinceBracket_ = 1;
  } else if (mode_ == Mode::kTag) {
    if (c == '>') {
      finishTag();
      sinceBracket_ = 2;
      beginValue(Mode::kText, hashOf({openElement(0), recentTag(0)}));
    } else if ((c == '"' || c == '\'') && tag_.ends_with('=')) {
      quote_ = c;
      beginValue(Mode::kAttribute, hashText(tag_));
    } else {
      tag_ += c;
    }
  } else if (mode_ == Mode::kAttribute && c == quote_) {
    finishValue();
    mode_ = Mode::kTag;
  } else {
    value_ += c;
    valueHash_ = hashOf({valueHash_, byte});
  }
}

void XmlState::finishTag() {
  if (tag_.empty()) return;
  const bool closing = tag_.front() == '/';
  const bool selfClosing = tag_.back() == '/';
  const bool declaration = tag_.front() == '?' || tag_.front() == '!';

  std::string_view name = tag_;
  if (closing) name.remove_prefix(1);
  name = name.substr(0, name.find_first_of(" \t\r\n/"));
  // Short form for the closing tag of a stat field.
  if (tag_ == "/") name = openElementName();
  const std::uint64_t element = hashText(name);

  if (closing) {
    const auto open = std::find_if(openElements_.rbegin(), openElements_.rend(),
                                   [&](const Element& e) { return e.hash == element; });
    if (open != openElements_.rend()) openElements_.erase(open.base() - 1, openElements_.end());
  } else if (!selfClosing && !declaration) {
    openElements_.push_back({std::string(name), element});
  }

  std::copy_backward(recentTags_, recentTags_ + kRecentTags - 1, recentTags_ + kRecentTags);
  recentTags_[0] = closing ? hashOf({element}) : element;
}

void XmlState::beginValue(Mode mode, std::uint64_t field) {
  mode_ = mode;
  field_ = field;
  value_.clear();
  valueHash_ = 0;
  earlierValues_ = &valuesByField_[field];
}

void XmlState::finishValue() {
  auto& earlier = *earlierValues_;
  const auto repeat = std::find(earlier.begin(), earlier.end(), value_);
  if (repeat != earlier.end()) {
    earlier.erase(repeat);
  } else if (earlier.size() == kValuesPerField) {
    earlier.pop_back();
  }
  earlier.push_front(value_);

  const std::string_view text = trimmed(value_);
  if (text.empty()) return;
  precedingValue_ = value_;

  if (mode_ == Mode::kText) {
    const std::uint64_t element = openElement(0);
    valuesByPlayer_[hashOf({player_, element})] = text;
    if (element == kSurname) player_ = hashText(text);
    if (element == kGivenName) player_ = hashOf({player_, hashText(text)});
  }
}

std::optional<std::string_view> XmlState::closingName() const {
  if (mode_ != Mode::kTag || !tag_.starts_with('/')) return std::nullopt;
  return std::string_view(tag_).substr(1);
}

const std::string* XmlState::samePlayerValue() const {
  if (mode_ != Mode::kText) return nullptr;
  const auto found = valuesByPlayer_.find(hashOf({player_, openElement(0)}));
  return found == valuesByPlayer_.end() ? nullptr : &found->second;
}

}  // namespace silpack::xml
