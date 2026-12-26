#include "files/xml/player_record.h"

#include <cctype>
#include <cmath>
#include <cstdlib>
#include <utility>

namespace silpack::xml {
namespace {

const std::uint64_t kPlayer = hashText("PLAYER");
const std::uint64_t kInnings = hashText("INNINGS");
const std::uint64_t kNumber = hashText("NUMBER");

bool isDigit(char c) { return std::isdigit(static_cast<unsigned char>(c)) != 0; }

/// The leading number in `text`. For innings, the digit after the point counts thirds.
double parseNumber(const std::string& text, bool innings) {
  std::size_t i = text.find_first_not_of(' ');
  if (i == std::string::npos) return 0;
  const std::size_t start = i;
  double whole = 0;
  while (i < text.size() && isDigit(text[i])) whole = whole * 10 + (text[i++] - '0');
  if (innings) return whole * 3 + (i + 1 < text.size() && isDigit(text[i + 1]) ? text[i + 1] - '0' : 0);
  return i < text.size() && text[i] == '.' ? std::atof(text.c_str() + start) : whole;
}

}  // namespace

void PlayerRecord::next(const XmlState& xml, std::uint8_t byte) {
  if (insideField_ && byte == '<') finishField(std::exchange(value_, {}));

  if (byte == '>' && xml.insideText() && xml.openElement(0) == kPlayer && xml.recentTag(0) == kPlayer) {
    precedingPlayerNumber_ = std::exchange(texts_[kNumber], {});
    numbers_.clear();
    texts_.clear();
    precedingNumber_ = 0;
  }

  const bool wasInside = std::exchange(insideField_, xml.insideText() && xml.openElement(1) == kPlayer);
  if (insideField_ && wasInside) {
    value_ += static_cast<char>(byte);
  } else {
    field_ = xml.openElement(0);
  }
}

void PlayerRecord::finishField(std::string_view text) {
  if (text.empty()) return;
  texts_[field_] = text;
  precedingNumber_ = numbers_[field_] = parseNumber(texts_[field_], field_ == kInnings);
}

double PlayerRecord::number(std::string_view field) const {
  const auto found = numbers_.find(hashText(field));
  return found == numbers_.end() ? -1 : found->second;
}

std::string_view PlayerRecord::text(std::string_view field) const {
  const auto found = texts_.find(hashText(field));
  return found == texts_.end() ? std::string_view{} : found->second;
}

double PlayerRecord::playingTime() const {
  for (const auto* field : {"AT_BATS", "INNINGS", "GAMES"}) {
    if (const double amount = number(field); amount >= 0) return amount;
  }
  return -1;
}

std::optional<int> PlayerRecord::earnedRuns() const {
  const double era = number("ERA");  // earned runs per nine innings
  const double thirds = number("INNINGS");
  if (era < 0 || thirds < 0) return std::nullopt;
  return static_cast<int>(std::lround(era * thirds / 27));
}

}  // namespace silpack::xml
