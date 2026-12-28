#include "files/dickens/line_wrap.h"

#include <algorithm>
#include <cstdint>
#include <span>
#include <stdexcept>
#include <vector>

#include "core/hash.h"

namespace silpack::dickens {
namespace {

using Line = std::span<const std::uint8_t>;

constexpr int kSlack = 3;  // a line may end so much before the width and still be wrapped

std::vector<Line> splitLines(ByteView text) {
  std::vector<Line> lines;
  std::size_t start = 0;
  for (std::size_t i = 0; i <= text.size(); ++i) {
    if (i == text.size() || text[i] == '\n') {
      lines.push_back(text.subspan(start, i - start));
      start = i + 1;
    }
  }
  return lines;
}

int lengthWithoutSpaces(Line line) {
  std::size_t end = line.size();
  while (end > 0 && line[end - 1] == ' ') --end;
  return static_cast<int>(end);
}

int firstWordLength(Line line) {
  return static_cast<int>(std::find(line.begin(), line.end(), ' ') - line.begin());
}

bool breaksAfter(std::uint8_t c) { return c == ' ' || c == '-'; }

}  // namespace

Bytes unwrap(ByteView text) {
  const std::vector<Line> lines = splitLines(text);
  Bytes result;
  result.reserve(text.size());
  for (std::size_t i = 0; i < lines.size(); ++i) {
    const Line line = lines[i];
    result.insert(result.end(), line.begin(), line.end());
    if (i + 1 == lines.size()) break;
    const Line next = lines[i + 1];
    // The widest line nearby stands for the width the text was wrapped to.
    int width = 0;
    for (std::size_t j = i >= 32 ? i - 32 : 0; j < std::min(lines.size(), i + 32); ++j) {
      width = std::max(width, lengthWithoutSpaces(lines[j]));
    }
    const bool wrapped = !line.empty() && !next.empty() && next[0] != ' ' && line[0] != ' ' &&
                         lengthWithoutSpaces(line) + 1 + firstWordLength(next) > width - kSlack;
    if (!wrapped) {
      result.push_back('\n');
    } else if (!breaksAfter(line.back())) {
      result.push_back(' ');
    }
  }
  return result;
}

std::int64_t WrapCoder::width() const {
  return *std::max_element(recentLengths_.begin(), recentLengths_.end());
}

Bytes WrapCoder::code(ByteView unwrapped, ByteView original, std::size_t maxSize) {
  if (unwrapped.size() > maxSize) throw std::runtime_error("Dickens text too long");
  auto extraBreaks = maxSize - unwrapped.size();
  Bytes result;
  result.reserve(unwrapped.size());
  std::size_t lineStart = 0;
  std::size_t at = 0;  // in the original, when encoding
  for (std::size_t i = 0; i < unwrapped.size(); ++i) {
    const std::uint8_t c = unwrapped[i];
    const bool candidate = breaksAfter(c) && i + 1 < unwrapped.size() && unwrapped[i + 1] != '\n';
    if (!candidate) {
      result.push_back(c);
      if (c == '\n') lineStart = result.size();
      ++at;
      continue;
    }

    std::uint32_t choice = kKeep;
    if (!original.empty()) {
      if (c == ' ' && original[at] == '\n') {
        choice = kBreakInstead;
      } else if (at + 1 < original.size() && original[at + 1] == '\n')
        choice = kBreakAfter;
    }
    std::size_t end = i + 1;
    while (end < unwrapped.size() && !breaksAfter(unwrapped[end]) && unwrapped[end] != '\n') ++end;
    const auto column = static_cast<std::int64_t>(result.size() - lineStart);
    const auto reach = column + static_cast<std::int64_t>(end - i);  // with the next word
    const auto over = static_cast<std::uint64_t>(std::clamp<std::int64_t>(reach - width(), -12, 12));
    const auto beforeEdge = static_cast<std::uint64_t>(std::clamp<std::int64_t>(column - width(), -30, 0));
    const std::uint64_t kind = c == ' ' ? 1 : 2;
    const std::uint64_t before = i > 0 ? unwrapped[i - 1] : 0;
    choice =
        coder_.code(model_, choice,
                    {hashOf({kind, over, lastBreak_}), hashOf({kind, over, before, lastBreak_}),
                     hashOf({kind, static_cast<std::uint64_t>(reach), static_cast<std::uint64_t>(column)}),
                     hashOf({kind, over, beforeEdge, lastBreak_})});

    if (choice == kKeep) {
      result.push_back(c);
      ++at;
      continue;
    }
    if (choice == kBreakAfter) {
      if (!extraBreaks) throw std::runtime_error("too many Dickens line breaks");
      --extraBreaks;
      result.push_back(c);
    } else if (choice != kBreakInstead || c != ' ') {
      throw std::runtime_error("invalid Dickens line break");
    }
    lastBreak_ = choice;
    recentLengths_[lines_++ % recentLengths_.size()] =
        static_cast<std::int64_t>(result.size() - lineStart) - (choice == kBreakAfter && c == ' ');
    result.push_back('\n');
    lineStart = result.size();
    at += choice == kBreakAfter ? 2 : 1;
  }
  return result;
}

}  // namespace silpack::dickens
