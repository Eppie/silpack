#include "files/reymont/pdf_frame.h"

#include <algorithm>
#include <charconv>

namespace silpack::reymont {
namespace {

bool isDigit(char c) { return c >= '0' && c <= '9'; }

/// The number at the start of `text`, or nothing if there is none or it is not written the usual way.
std::optional<std::int64_t> readNumber(std::string_view text, std::size_t& length) {
  if (text.starts_with('+')) text.remove_prefix(1);
  std::int64_t number = 0;
  const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), number);
  length = static_cast<std::size_t>(end - text.data());
  constexpr std::size_t kLongest = 12;
  if (error != std::errc() || length > kLongest || std::to_string(number) != text.substr(0, length)) {
    return std::nullopt;
  }
  return number;
}

std::string withSign(std::int64_t number) { return (number >= 0 ? "+" : "") + std::to_string(number); }

/// Whether `text` ends with the name of a font. Fonts keep their numbers, since they are the same on
/// every page.
bool endsWithFont(std::string_view text) {
  if (!text.ends_with(' ')) return false;
  text.remove_suffix(1);
  while (!text.empty() && isDigit(text.back())) text.remove_suffix(1);
  return text.ends_with("/F");
}

}  // namespace

std::string NumberShortener::convert(std::string_view line, bool restores) {
  if (line.find(" 0 R") != std::string_view::npos || line.find(" 0 obj") != std::string_view::npos) {
    return convertReferences(line, restores);
  }
  return convertPageNumber(line, restores);
}

std::string NumberShortener::convertReferences(std::string_view line, bool restores) {
  std::string result;
  while (!line.empty()) {
    const bool isStart = result.empty() || result.back() == ' ' || result.back() == '[';
    std::size_t length = 0;
    const bool hasSign = line[0] == '+' || line[0] == '-';
    const auto number =
        isStart && hasSign == restores ? readNumber(line, length) : std::optional<std::int64_t>{};
    length += restores && line[0] == '+';
    const std::string_view rest = number ? line.substr(length) : std::string_view{};
    if (!number || !(rest.starts_with(" 0 R") || rest.starts_with(" 0 obj")) || endsWithFont(result)) {
      result += line[0];
      line.remove_prefix(1);
      continue;
    }
    std::int64_t& last = result.ends_with("/Parent ") ? lastParent_ : lastObject_;
    const std::int64_t object = restores ? last + *number : *number;
    result += restores ? std::to_string(object) : withSign(object - last);
    last = object;
    line = rest;
  }
  return result;
}

std::string NumberShortener::convertPageNumber(std::string_view line, bool restores) {
  constexpr std::string_view kStart = "[(", kEnd = ")]TJ", kNext = "=";
  std::string result;
  while (true) {
    const std::size_t start = line.find(kStart);
    if (start == std::string_view::npos) return result.append(line);
    result += line.substr(0, start + kStart.size());
    line.remove_prefix(start + kStart.size());
    if (restores && line.starts_with(kNext) && line.substr(1).starts_with(kEnd)) {
      result += std::to_string(++lastPage_);
      line.remove_prefix(1);
      continue;
    }
    std::size_t length = 0;
    const auto number = readNumber(line, length);
    if (!number || line[0] == '+' || !line.substr(length).starts_with(kEnd)) continue;
    result += *number == lastPage_ + 1 && !restores ? kNext : line.substr(0, length);
    line.remove_prefix(length);
    lastPage_ = *number;
  }
}

void PositionFollower::next(std::string_view line, std::size_t position) {
  constexpr std::size_t kEntrySize = 20;
  if (line == "xref\n") {
    tablePosition_ = position;
    place_ = Place::kTableStart;
  } else if (line == "startxref\n") {
    place_ = Place::kTableReference;
  } else if (place_ == Place::kTableStart) {
    place_ = Place::kTable;  // this line said how many entries there are
    entry_ = 0;
  } else if (place_ == Place::kTable && line.size() == kEntrySize) {
    ++entry_;
  } else {
    place_ = Place::kElsewhere;
    std::size_t length = 0;
    const auto number = readNumber(line, length);
    if (number && line.substr(length).starts_with(" 0 obj")) objects_[*number] = position;
  }
}

std::string PositionFollower::expected() const {
  if (place_ == Place::kTableReference) return std::to_string(tablePosition_) + '\n';
  if (place_ != Place::kTable) return "";
  const auto found = objects_.find(entry_);
  if (found == objects_.end()) return "";
  const std::string digits = std::to_string(found->second);
  return std::string(10 - std::min<std::size_t>(digits.size(), 10), '0') + digits + " 00000 n \n";
}

std::string lengthLine(std::size_t length) {
  std::string digits = std::to_string(length);
  digits.resize(std::max<std::size_t>(digits.size(), 10), ' ');
  return "/Length " + digits + '\n';
}

std::optional<std::size_t> streamLength(std::string_view text) {
  constexpr std::string_view kHead = ">>\nstream\n";
  text.remove_prefix(std::min(text.find('\n') + 1, text.size()));
  if (!text.starts_with(kHead)) return std::nullopt;
  const std::string_view stream = text.substr(kHead.size() - 1);  // with the line feed before it
  const std::size_t end = stream.find("\nendstream");
  if (end == std::string_view::npos) return std::nullopt;
  return end;
}

}  // namespace silpack::reymont
