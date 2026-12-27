#include "files/samba/pdf_page.h"

#include <algorithm>
#include <charconv>
#include <cmath>

#include "core/hash.h"

namespace silpack::samba {
namespace {

/// A number such as -13.56, without an exponent.
double readNumber(std::string_view text) {
  while (text.starts_with(' ')) text.remove_prefix(1);
  const bool isNegative = text.starts_with('-');
  if (isNegative) text.remove_prefix(1);
  double digits = 0.0;
  double scale = 1.0;
  bool isFraction = false;
  for (const char c : text) {
    if (c == '.' && !isFraction) {
      isFraction = true;
    } else if (c >= '0' && c <= '9') {
      digits = digits * 10.0 + (c - '0');
      if (isFraction) scale *= 10.0;
    } else {
      break;
    }
  }
  return (isNegative ? -digits : digits) / scale;
}

/// Everything after `label`, or nothing if it is not there.
std::string_view after(std::string_view text, std::string_view label) {
  const auto found = text.find(label);
  return found == std::string_view::npos ? std::string_view{} : text.substr(found + label.size());
}

/// Six digits, without zeros at the end.
std::string asPdfNumber(double number) {
  std::array<char, 32> buffer;
  const auto end = std::to_chars(buffer.data(), buffer.data() + buffer.size(), number, std::chars_format::general, 6);
  return {buffer.data(), end.ptr};
}

// Some producers put the text on a new line. HTMLDOC puts it on the same line
// as a command to move the pen, set character spacing, change the font or set a color.
bool startsString(std::string_view line) {
  while (line.ends_with(' ')) line.remove_suffix(1);
  return line.empty() || line.ends_with(" Td") || line.ends_with(" Tc") || line.ends_with(" Tf") ||
         line.ends_with(" rg");
}

// Compact moves have three bytes followed by a newline. A literal marker
// at the start of a line is doubled.
constexpr char kMove = '~';
constexpr int kGapOrigin = 60;
constexpr int kRoundingOrigin = 64;

int decimalScale(double number) {
  if (number >= 100) return 1000;
  if (number >= 10) return 10000;
  if (number >= 1) return 100000;
  return 1000000;
}

double roundToPixels(double tenths) { return std::floor(tenths * 4096.0 + 0.5) / 4096.0; }

}  // namespace

void PdfPage::readFonts(std::string_view frame) {
  while (!frame.empty()) {
    const auto end = frame.find("endobj");
    const std::string_view object = frame.substr(0, end);
    frame = end == std::string_view::npos ? std::string_view{} : frame.substr(end + 6);
    const std::string_view name = after(object, "/Name/");
    std::string_view widths = after(object, "/Widths[");
    if (name.empty() || widths.empty()) continue;
    Font font;
    font.first = static_cast<std::size_t>(readNumber(after(object, "/FirstChar ")));
    widths = widths.substr(0, widths.find(']'));
    while (true) {
      const auto start = widths.find_first_of("0123456789");
      if (start == std::string_view::npos) break;
      widths.remove_prefix(start);
      font.widths.push_back(readNumber(widths));
      widths.remove_prefix(std::min(widths.find_first_of(" \n"), widths.size()));
    }
    fonts_[std::string(name.substr(0, name.find_first_of("/ \n")))] = std::move(font);
  }
}

void PdfPage::next(std::uint8_t byte) {
  const char c = static_cast<char>(byte);
  if (insideString_) {
    if (isEscaped_) {
      isEscaped_ = false;
    } else if (c == '\\') {
      isEscaped_ = true;
      return;
    } else if (c == ')') {
      insideString_ = false;
      return;
    }
    if (font_ && byte >= font_->first && byte - font_->first < font_->widths.size()) {
      width_ += roundToPixels(font_->widths[byte - font_->first] * size_ / 100.0);
    }
    if (lastString_ == 0 && letterBeforeGap_ != 0) {
      gapOfPair_[std::uint32_t{letterBeforeGap_} << 8 | byte] = gap_;
      letterBeforeGap_ = 0;
    }
    lastString_ = hashOf({lastString_, byte});
    lastLetter_ = byte;
    return;
  }
  if (c == '\n') {
    finishLine();
    line_.clear();
  } else if (c == '(' && startsString(line_)) {
    // Let LetterMatch follow a new line of text in the original manual.
    if (!line_.empty()) wasGapWide_ = true;
    insideString_ = true;
    width_ = 0.0;
    lastString_ = 0;
  } else {
    line_ += c;
  }
}

// Use the printed number only to choose a candidate. Every substitution
// has to reproduce it exactly, including its decimal places.
std::string PdfPage::compactMove(std::string_view line) const {
  if (line.starts_with(kMove)) return std::string(1, kMove) + std::string(line);
  if (!isMove_ || !line.ends_with(" 0 Td")) return {};
  const double move = readNumber(line);
  if (!(move > 0 && move < 1000 && width_ >= 0 && width_ < 10000)) return {};
  const int gap = static_cast<int>(std::round((move - width_ / 10) / kDot));
  if (gap < -26 || gap > 63) return {};
  const double distance = distanceFor(gap);
  const double scale = decimalScale(distance);
  const double rounding = std::round(move * scale) - std::round(distance * scale);
  if (std::abs(rounding) > 24) return {};
  std::string compact = {kMove, static_cast<char>(gap + kGapOrigin),
                         static_cast<char>(rounding + kRoundingOrigin)};
  return restoreMove(compact) == line ? compact : std::string{};
}

std::string PdfPage::restoreMove(std::string_view line) const {
  if (!line.starts_with(kMove)) return {};
  if (line.size() >= 2 && line[1] == kMove) return std::string(line.substr(1));
  if (line.size() != 3) return {};
  const double distance = distanceFor(line[1] - kGapOrigin);
  const double scale = decimalScale(distance);
  const double move = (std::round(distance * scale) + (line[2] - kRoundingOrigin)) / scale;
  return asPdfNumber(move) + " 0 Td";
}

Bytes PdfPage::rewrite(ByteView bytes, bool compact) {
  Bytes result;
  std::string_view rest(reinterpret_cast<const char*>(bytes.data()), bytes.size());
  while (!rest.empty()) {
    const auto end = rest.find('\n');
    const auto line = rest.substr(0, end);
    const auto replacement = compact ? compactMove(line) : restoreMove(line);
    const std::string_view output = replacement.empty() ? line : std::string_view(replacement);
    result.insert(result.end(), output.begin(), output.end());
    for (char c : compact ? output : line) next(static_cast<std::uint8_t>(c));
    if (end == std::string_view::npos) break;
    next('\n');
    result.push_back('\n');
    rest.remove_prefix(end + 1);
  }
  return result;
}

void PdfPage::finishLine() {
  if (line_.starts_with(kMove)) line_ = restoreMove(line_);
  const bool wasMove = isMove_;
  isMove_ = line_ == "Tj" || (isMove_ && line_.ends_with(" Tf"));
  if (line_.ends_with(" Tf") && line_.starts_with("/")) {
    const std::string_view name = std::string_view(line_).substr(1, line_.find(' ') - 1);
    const auto font = fonts_.find(name);
    font_ = font == fonts_.end() ? nullptr : &font->second;
    size_ = readNumber(std::string_view(line_).substr(name.size() + 2));
    // The real size is a multiple of 1/11; the file only has six digits of it.
    if (std::abs(size_ * 11.0 - std::floor(size_ * 11.0 + 0.5)) < 0.01) size_ = std::floor(size_ * 11.0 + 0.5) / 11.0;
  } else if (line_.ends_with(" Tm")) {
    fromLineStart_ = 0.0;
  } else if (wasMove && line_.ends_with(" Td")) {
    const double move = readNumber(line_);
    if (line_.ends_with(" 0 Td")) {
      gap_ = static_cast<int>(std::floor((move - width_ / 10.0) / kDot + 0.5));
      wasGapWide_ = gap_ >= kWideGap;
      lastGap_[wasGapWide_] = gap_;
      letterBeforeGap_ = lastLetter_;
      fromLineStart_ += move;
    } else {
      wasGapWide_ = true;
      fromLineStart_ = 0.0;
    }
  }
}

double PdfPage::distanceFor(int gap) const {
  return (width_ + std::floor(gap * kDot * 10.0 * 4096.0) / 4096.0) / 10.0;
}

std::string PdfPage::moveFor(int gap) const { return asPdfNumber(distanceFor(gap)); }

PdfPage::Guess PdfPage::guess(int gap) const {
  if (line_.starts_with(kMove)) {
    const int valid = std::clamp(gap, -26, 63);
    if (line_.size() == 1) return {static_cast<char>(valid + kGapOrigin), 0};
    const int miss = line_[1] - kGapOrigin - valid;
    return {static_cast<char>(kRoundingOrigin), static_cast<std::size_t>(std::abs(miss))};
  }
  constexpr int kMaxDistance = 40;
  for (int i = 0; i <= 2 * kMaxDistance; ++i) {
    const int distance = i % 2 == 0 ? i / 2 : -(i / 2 + 1);
    const std::string move = moveFor(gap + distance);
    // The last digit may be off by a little.
    if (!move.starts_with(line_) && !(line_.size() == move.size() && move.starts_with(std::string_view(line_).substr(0, line_.size() - 1))))
      continue;
    return {line_.size() < move.size() ? move[line_.size()] : '\n', static_cast<std::size_t>(std::abs(distance))};
  }
  return {0, kMaxDistance + 1};
}

PdfPage::Guess PdfPage::guessLikePair(std::uint8_t nextLetter) const {
  const auto found = gapOfPair_.find(std::uint32_t{lastLetter_} << 8 | nextLetter);
  return guess(found == gapOfPair_.end() ? lastGap_[1] : found->second);
}

char PdfPage::guessNewLine() const {
  const std::string move = asPdfNumber(-fromLineStart_);
  if (!move.starts_with(line_)) return 0;
  return line_.size() < move.size() ? move[line_.size()] : '\n';
}

}  // namespace silpack::samba
