#include "files/reymont/novel.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdlib>
#include <stdexcept>
#include <utility>

#include "files/reymont/pdf_frame.h"
#include "files/reymont/pdf_writer.h"
#include "files/reymont/text_line.h"
#include "files/reymont/typesetting.h"

namespace silpack::reymont {
namespace {

constexpr std::string_view kExpected = "=\n";  // stands for a line that follows from the rest

/// A decimal number as thousandths, or nothing if it is not written as pdfTeX would write it.
std::optional<std::int64_t> readDecimal(std::string_view text) {
  constexpr std::int64_t kMost = 100'000'000;
  const std::string_view digits = text.substr(text.starts_with('-'));
  const std::size_t point = std::min(digits.find('.'), digits.size());
  std::int64_t number = 0;
  for (std::size_t i = 0; i < std::max(digits.size(), point + 4); ++i) {
    if (i == point) continue;
    const char digit = i < digits.size() ? digits[i] : '0';
    if (digit < '0' || digit > '9' || number > kMost) return std::nullopt;
    number = number * 10 + (digit - '0');
  }
  if (text.starts_with('-')) number = -number;
  if (asDecimal(number) != text) return std::nullopt;
  return number;
}

/// Removes the last word from `text`.
std::string_view takeLastWord(std::string_view& text) {
  const std::size_t start = text.find_last_of(" \n") + 1;  // 0 if there is none
  const std::string_view word = text.substr(start);
  text = text.substr(0, start == 0 ? 0 : start - 1);
  return word;
}

bool startsParagraph(const std::string& text, std::size_t position) {
  return position == 0 || text[position - 1] == '\n';
}

std::string writeBlock(const std::string& text, const TextBlock& block) {
  std::string code;
  LineMover mover(block.isIndented, block.leadX, block.leadY);
  for (const TextBlock::Line& line : block.lines) {
    if (&line != &block.lines.front()) code += mover.next(startsParagraph(text, line.begin));
    TextLine shown;
    const LineSource source(std::string_view(text).substr(line.begin, line.end - line.begin), line.isHyphenated);
    for (const LineSource::Item& item : source.items) shown.letters += static_cast<char>(item.letter);
    shown.skips = line.skips;
    code += writeLine(shown);
  }
  return code;
}

// A line of text on its way from the page into a block.
struct FoundLine {
  TextLine text;
  bool isIndented;
  std::string move;  // from the line before, if that is in the same block
};

/// Whether the line looks like the last one of a paragraph: its spaces are as wide as they should
/// be, although it is not full.
bool looksFinal(const FoundLine& line) {
  const Measure size = measure(line.text);
  const Length width = widthOfLine(line.isIndented);
  if (size.spaces == 0) return std::abs(size.width - width) > 65536;
  return countSurprises(line.text, spacingOfLastLine(size, width), 0) <
         countSurprises(line.text, justify(size, width), 0);
}

// Finds the blocks in the pages.
class BlockFinder {
 public:
  explicit BlockFinder(Novel& novel) : novel_(novel) {}

  /// Returns the line without the blocks in it.
  std::string takeBlocks(std::string_view line);
  void finish() {
    if (lastLine_) novel_.text += '\n';
  }

 private:
  /// Reads the lines from the start of `code`, and returns how much was taken.
  std::size_t takeBlock(std::string_view code);
  std::vector<FoundLine> findLines(std::string_view code) const;
  /// How many of the lines come out right with the leads of the block.
  std::size_t countRightMoves(const std::vector<FoundLine>& lines, const TextBlock& block) const;
  void findLeads(const std::vector<FoundLine>& lines, TextBlock& block) const;
  void addText(FoundLine line, TextBlock& block);

  Novel& novel_;
  std::int64_t x_ = 0;  // on the page, in thousandths of a PDF unit
  bool isBodyFont_ = false;
  std::optional<FoundLine> lastLine_;
  int lastLeadY_ = 0;
};

constexpr std::int64_t kPrintedIndent = 27879;
constexpr std::array<std::int64_t, 2> kMargins = {87940, 131776};  // of right and left pages

std::string BlockFinder::takeBlocks(std::string_view line) {
  if (line.ends_with(" cm\n")) {
    std::string_view words = line.substr(0, line.size() - 4);
    takeLastWord(words);
    x_ = readDecimal(takeLastWord(words)).value_or(0);
    return std::string(line);
  }
  std::string rest;
  while (true) {
    const std::size_t move = line.find(" Td[");
    if (move == std::string_view::npos) return rest.append(line);
    std::string_view words = line.substr(0, move);
    line.remove_prefix(move + kMove.size());
    rest.append(words).append(kMove);

    const std::int64_t y = readDecimal(takeLastWord(words)).value_or(0);
    x_ += readDecimal(takeLastWord(words)).value_or(0);
    if (words.ends_with(" Tf")) isBodyFont_ = words.ends_with("/F17 10.909 Tf");
    if (isBodyFont_ && y != 0) line.remove_prefix(takeBlock(line));
  }
}

std::vector<FoundLine> BlockFinder::findLines(std::string_view code) const {
  std::vector<FoundLine> lines;
  std::int64_t x = x_;
  std::string lastMove;
  while (true) {
    const bool isPlain = std::ranges::find(kMargins, x) != kMargins.end();
    const bool isIndented = std::ranges::find(kMargins, x - kPrintedIndent) != kMargins.end();
    if (!isPlain && !isIndented) return lines;
    std::size_t length = 0;
    auto text = readLine(code, length);
    if (!text) return lines;
    const bool isKnown = std::ranges::all_of(
        text->letters, [](char c) { return roman_font::width(static_cast<std::uint8_t>(c)) != 0; });
    if (!isKnown) return lines;
    lines.push_back({std::move(*text), isIndented, lastMove});
    code.remove_prefix(length);

    const std::size_t move = code.find(" Td[");
    constexpr std::size_t kLongestMove = 20;
    if (move > kLongestMove || !code.starts_with(' ')) return lines;
    std::string_view words = code.substr(1, move - 1);
    const auto y = readDecimal(takeLastWord(words));
    const auto change = readDecimal(words);
    if (!change || (y != -13549 && y != -13550)) return lines;
    x += *change;
    lastMove = code.substr(0, move + kMove.size());
    code.remove_prefix(lastMove.size());
  }
}

std::size_t BlockFinder::countRightMoves(const std::vector<FoundLine>& lines, const TextBlock& block) const {
  LineMover mover(block.isIndented, block.leadX, block.leadY);
  std::size_t count = 1;
  while (count < lines.size() && mover.next(lines[count].isIndented) == lines[count].move) ++count;
  return count;
}

/// Tries all positions that would be rounded to what the PDF file says, for the one that explains the
/// skips in the lines best.
void BlockFinder::findLeads(const std::vector<FoundLine>& lines, TextBlock& block) const {
  constexpr int kMostLead = 33;
  std::size_t fewest = lines.size() + 1;
  for (int i = 0; i <= 2 * kMostLead; ++i) {
    const int lead = i % 2 ? i / 2 + 1 : -i / 2;
    LineMover mover(block.isIndented, lead, 0);
    std::size_t surprises = 0;
    for (std::size_t k = 0; k < lines.size() && surprises < fewest; ++k) {
      if (k > 0) mover.next(lines[k].isIndented);
      const Measure size = measure(lines[k].text);
      const Length width = widthOfLine(lines[k].isIndented);
      const bool isFinal = k + 1 < lines.size() ? lines[k + 1].isIndented : looksFinal(lines[k]);
      const Spacing spacing = isFinal ? spacingOfLastLine(size, width) : justify(size, width);
      surprises += countSurprises(lines[k].text, spacing, mover.leadX()) > 0;
    }
    if (surprises < fewest) {
      fewest = surprises;
      block.leadX = lead;
    }
  }

  // The same as for the last block, if possible.
  std::size_t most = 0;
  int best = 0;
  for (int i = -1; i <= 2 * kMostLead && most < lines.size(); ++i) {
    block.leadY = i < 0 ? lastLeadY_ : i - kMostLead;
    const std::size_t count = countRightMoves(lines, block);
    if (count > most) {
      most = count;
      best = block.leadY;
    }
  }
  block.leadY = best;
}

void BlockFinder::addText(FoundLine line, TextBlock& block) {
  std::string& text = novel_.text;
  if (lastLine_) {
    const auto lastLetter = [&](std::size_t age) {
      return text.size() > age ? static_cast<std::uint8_t>(text[text.size() - 1 - age]) : std::uint8_t{0};
    };
    if (line.isIndented || (block.lines.empty() && looksFinal(*lastLine_))) {
      text += '\n';
    } else if (lastLetter(0) != '-') {
      text += ' ';
    } else if (isLetter(lastLetter(1)) && isLetter(static_cast<std::uint8_t>(line.text.letters[0]))) {
      text.pop_back();
      TextBlock::Line& split = block.lines.empty() ? novel_.blocks.back().lines.back() : block.lines.back();
      split.isHyphenated = true;
      --split.end;
    }
  }
  TextBlock::Line added;
  added.begin = text.size();
  for (std::size_t i = 0; i < line.text.letters.size(); ++i) {
    if (isSpace(line.text.skips[i])) text += ' ';
    text += line.text.letters[i];
  }
  added.end = text.size();
  added.skips = line.text.skips;
  block.lines.push_back(std::move(added));
  lastLine_ = std::move(line);
}

std::size_t BlockFinder::takeBlock(std::string_view code) {
  std::vector<FoundLine> lines = findLines(code);
  if (lines.empty()) return 0;

  TextBlock block;
  block.isIndented = lines[0].isIndented;
  findLeads(lines, block);
  lastLeadY_ = block.leadY;
  lines.resize(countRightMoves(lines, block));
  x_ += (lines.back().isIndented - lines.front().isIndented) * kPrintedIndent;
  for (FoundLine& line : lines) addText(std::move(line), block);
  const std::size_t length = writeBlock(novel_.text, block).size();
  novel_.blocks.push_back(std::move(block));
  return length;
}

std::string_view firstLine(std::string_view text) {
  return text.substr(0, std::min(text.find('\n'), text.size() - 1) + 1);
}

}  // namespace

std::optional<Novel> unpack(std::string_view file) {
  if (!file.starts_with("%PDF-1.3\n")) return std::nullopt;
  Novel novel;
  BlockFinder finder(novel);
  NumberShortener numbers;
  PositionFollower positions;
  for (std::size_t position = 0; position < file.size();) {
    const std::string_view line = firstLine(file.substr(position));
    const auto length = streamLength(file.substr(position));
    if (line == positions.expected()) {
      novel.frame += kExpected;
    } else if (length && line == lengthLine(*length)) {
      novel.frame += kExpected;
    } else {
      novel.frame += numbers.shorten(finder.takeBlocks(line));
    }
    positions.next(line, position);
    position += line.size();
  }
  finder.finish();
  if (novel.blocks.empty() || packUp(novel) != file) return std::nullopt;
  return novel;
}

std::string packUp(const Novel& novel) {
  std::string file;
  NumberShortener numbers;
  PositionFollower positions;
  auto block = novel.blocks.begin();
  std::optional<std::size_t> openLength;  // where the length of the next stream goes
  std::size_t streamStart = 0;

  std::string_view rest = novel.frame;
  while (!rest.empty()) {
    const std::string_view packed = firstLine(rest);
    rest.remove_prefix(packed.size());
    const std::size_t position = file.size();
    if (packed == kExpected) {
      const std::string expected = positions.expected();
      if (expected.empty()) openLength = position;
      file += expected.empty() ? lengthLine(0) : expected;
    } else {
      const std::string line = numbers.restore(packed);
      if (line.starts_with("endstream") && openLength) {
        const std::string length = lengthLine(position - streamStart);
        file.replace(*openLength, length.size(), length);
        openLength.reset();
      }
      std::size_t done = 0;
      for (std::size_t move = line.find(kMove); move != std::string::npos; move = line.find(kMove, done)) {
        const std::size_t end = move + kMove.size();
        file.append(line, done, end - done);
        done = end;
        const bool isBlockMissing = move > 0 && line[move - 1] >= '0' && line[move - 1] <= '9' &&
                                    end < line.size() && line[end] != '[';
        if (!isBlockMissing) continue;
        if (block == novel.blocks.end()) throw std::runtime_error("a block of text is missing");
        file += writeBlock(novel.text, *block++);
      }
      file.append(line, done);
      if (line == "stream\n") streamStart = file.size();
    }
    positions.next(std::string_view(file).substr(position), position);
  }
  return file;
}

}  // namespace silpack::reymont
