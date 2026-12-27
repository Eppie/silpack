#include "files/reymont/layout_coder.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <string_view>

#include "core/hash.h"
#include "files/reymont/pdf_writer.h"

namespace silpack::reymont {
namespace {

/// Tells apart how full a line is: 0 for overfull, then finer steps around the normal width.
std::uint64_t levelOf(double stretch) {
  if (stretch < -1.0) return 0;
  if (stretch < 0.0) return 1 + static_cast<std::uint64_t>((stretch + 1.0) * 6.0);
  if (stretch < 2.0) return 7 + static_cast<std::uint64_t>(stretch * 8.0);
  return 23 + static_cast<std::uint64_t>(std::min(stretch, 10.0));
}

/// Groups letters by the role they play in a syllable.
std::uint64_t kindOfLetter(std::uint8_t c) {
  if (!isLetter(c)) return 0;
  constexpr std::string_view kVowels = "aeiouy\241\246\363";
  return kVowels.find(static_cast<char>(c | 0x20)) != std::string_view::npos ? 1 : 2;
}

}  // namespace

void LayoutCoder::code(std::vector<TextBlock>& blocks) {
  std::size_t count = blocks.size();
  count = coder_.codeEvenly(static_cast<std::uint32_t>(count), 32);
  blocks.resize(count);
  std::size_t position = 0;
  for (TextBlock& block : blocks) {
    if (!block.lines.empty()) position = block.lines[0].begin;
    std::size_t lineCount = block.lines.size();
    lineCount = static_cast<std::size_t>(
        numbers_.code(coder_, static_cast<std::int64_t>(lineCount), hashOf({lastLineCount_, 1}), 1));
    lastLineCount_ = lineCount;
    block.lines.resize(lineCount);
    if (lineCount > 0) block.lines[0].begin = position;
    codeBlock(block);
    if (lineCount == 0) continue;
    const TextBlock::Line& last = block.lines.back();
    position = last.end + (letterAt(last.end) == ' ' || letterAt(last.end) == '\n');
  }
}

void LayoutCoder::codeBlock(TextBlock& block) {
  if (block.lines.empty()) return;
  const std::size_t start = block.lines[0].begin;
  const bool startsParagraph = start == 0 || letterAt(start - 1) == '\n';
  block.isIndented = coder_.code(surprises_, block.isIndented, {hashOf({startsParagraph, 2}), hashOf({block.lines.size(), 2})});
  const auto codeLead = [&](int& lead, int before, std::uint64_t kind) {
    lead = static_cast<int>(numbers_.code(coder_, lead, hashOf({static_cast<std::uint64_t>(before), kind}),
                                          hashOf({block.isIndented, kind})));
  };
  codeLead(block.leadX, lastBlocks_[1].leadX + 100 * lastBlocks_[1].isIndented, 2);
  codeLead(block.leadY, lastBlocks_[0].leadY, 3);
  lastBlocks_[1] = std::move(lastBlocks_[0]);
  lastBlocks_[0] = {{}, block.isIndented, block.leadX, block.leadY};

  LineMover mover(block.isIndented, block.leadX, block.leadY);
  for (std::size_t i = 0; i < block.lines.size(); ++i) {
    TextBlock::Line& line = block.lines[i];
    bool isIndented = block.isIndented;
    if (i > 0) {
      const std::size_t end = block.lines[i - 1].end;
      isIndented = letterAt(end) == '\n';
      line.begin = end + (isIndented || letterAt(end) == ' ');
      mover.next(isIndented);
    }
    const Length width = widthOfLine(isIndented);
    codeEnd(line, width);
    codeSkips(line, width, mover.leadX());
  }
}

void LayoutCoder::codeEnd(TextBlock::Line& line, Length width) {
  constexpr double kLoosest = 10.0;
  constexpr double kTightest = -1.5;

  // A place where the line may end, and how far its spaces would have to stretch.
  struct Candidate {
    std::size_t end;
    bool isHyphen;
    double stretch;
  };
  std::vector<Candidate> candidates;
  const auto addCandidate = [&](std::size_t end, bool isHyphen, const Measure& measure) {
    const double stretch = stretchOf(measure, width);
    if (stretch <= kLoosest) candidates.push_back({end, isHyphen, stretch});
    return stretch;
  };
  Measure size;
  std::uint8_t last = 0;
  bool isTooWide = false;
  std::size_t position = line.begin;
  for (; !isParagraphEnd(position) && !isTooWide; ++position) {
    const std::uint8_t c = letterAt(position);
    if (c == ' ') {
      isTooWide = addCandidate(position, false, size) < kTightest;
      size.addSpace(isCapital(last));
      last = 0;
      continue;
    }
    if (last != 0) {
      if (isLetter(last) && isLetter(c)) {
        Measure split = size;
        split.addKern(kernOf(last, '-').steps);
        split.addLetter('-');
        addCandidate(position, true, split);
      } else if (last == '-') {
        addCandidate(position, false, size);
      }
      size.addKern(kernOf(last, c).steps);
    }
    size.addLetter(c);
    last = c;
  }
  const bool isRestShort = isParagraphEnd(position) && size.width <= width;

  while (!isParagraphEnd(position)) ++position;

  const std::size_t actualEnd = line.end;
  const bool actualHyphen = line.isHyphenated;
  const auto isActual = [&](const Candidate& candidate) {
    return candidate.end == actualEnd && candidate.isHyphen == actualHyphen;
  };
  const bool isUsual = (actualEnd == position && !actualHyphen) || std::ranges::any_of(candidates, isActual);
  if (coder_.code(surprises_, !isUsual, {4, 4})) {
    line.end = line.begin + static_cast<std::size_t>(
                                numbers_.code(coder_, static_cast<std::int64_t>(actualEnd - line.begin), 4));
    line.isHyphenated = coder_.code(surprises_, actualHyphen, {5, 5});
    return;
  }
  line.end = position;
  line.isHyphenated = false;
  double stretch = 0.0;
  for (std::size_t i = 0; i < candidates.size(); ++i) {
    const Candidate& candidate = candidates[i];
    const auto nextSpace = std::find_if(candidates.begin() + static_cast<std::ptrdiff_t>(i) + 1, candidates.end(),
                                        [](const Candidate& other) { return !other.isHyphen; });
    const std::uint64_t level = levelOf(candidate.stretch) << 1 | candidate.isHyphen;
    const std::uint64_t nextLevel = nextSpace == candidates.end() ? 99 : levelOf(nextSpace->stretch);
    const std::uint8_t before = letterAt(candidate.end - 1), after = letterAt(candidate.end);
    const std::uint64_t kinds = candidate.isHyphen ? hashOf({kindOfLetter(letterAt(candidate.end - 2)), kindOfLetter(before),
                                                             kindOfLetter(after), kindOfLetter(letterAt(candidate.end + 1))})
                                                   : 0;
    const bool isEnd = coder_.code(
        ends_, isActual(candidate),
        {hashOf({level, nextLevel, isRestShort}), hashOf({level, kinds, isRestShort}),
         hashOf({level, nextLevel, kinds}),
         hashOf({level, levelOf(lastStretch_), wasHyphenated_, isRestShort}),
         candidate.isHyphen ? hashOf({before, after, letterAt(candidate.end + 1), level / 8}) : hashOf({level, before})});
    if (!isEnd) continue;
    line.end = candidate.end;
    line.isHyphenated = candidate.isHyphen;
    stretch = candidate.stretch;
    break;
  }
  lastStretch_ = stretch;
  wasHyphenated_ = line.isHyphenated;
}

void LayoutCoder::codeSkips(TextBlock::Line& line, Length width, Length lead) {
  const LineSource source(std::string_view(text_).substr(line.begin, line.end - line.begin), line.isHyphenated);
  const auto& items = source.items;
  Measure size;
  bool hasNews = false;
  for (std::size_t i = 0; i < items.size(); ++i) {
    if (items[i].followsSpace) {
      size.addSpace(items[i].followsCapital);
    } else if (i > 0) {
      const Kern& kern = kernOf(items[i - 1].letter, items[i].letter);
      size.addKern(kern.steps);
      hasNews |= !kern.isKnown;
    }
    size.addLetter(items[i].letter);
  }
  const bool isFinal = isParagraphEnd(line.end);
  Spacing spacing = isFinal ? spacingOfLastLine(size, width) : justify(size, width);

  const auto advance = [&](Pen& pen, std::size_t i) {
    if (items[i].followsSpace) {
      pen.advance(items[i].followsCapital ? spacing.afterCapital : spacing.normal);
    } else {
      pen.advance(roman_font::kern(kernOf(items[i - 1].letter, items[i].letter).steps));
    }
  };

  std::vector<int> expected(items.size());
  Pen pen(lead);
  for (std::size_t i = 0; i < items.size(); ++i) {
    if (i > 0) advance(pen, i);
    expected[i] = pen.expectedSkip();
    pen.skip(expected[i]);
    pen.addLetter(items[i].letter);
  }
  const bool isSurprise = coder_.code(surprises_, line.skips != expected, {hasNews, hashOf({hasNews, isFinal})});
  if (!isSurprise) {
    line.skips = std::move(expected);
  } else {
    // One by one, each based on how it really went so far.
    line.skips.resize(items.size());
    pen = Pen(lead);
    std::uint64_t lastKind = 0;
    for (std::size_t i = 0; i < items.size(); ++i) {
      if (i > 0) advance(pen, i);
      const int guess = pen.expectedSkip();
      Kern* kern = i > 0 && !items[i].followsSpace ? &kernOf(items[i - 1].letter, items[i].letter) : nullptr;
      const std::uint64_t kind = i == 0 ? 0 : !kern ? 1 : kern->isKnown ? 2 : 3;
      const int off = static_cast<int>(
          skips_.code(coder_, line.skips[i] - guess, hashOf({kind, hasNews}), hashOf({kind, lastKind})));
      line.skips[i] = guess + off;
      if (kern && kernSteps(line.skips[i]) != kern->steps && std::abs(off) > 2) {
        pen.advance(-roman_font::kern(kern->steps));
        kern->steps = kernSteps(line.skips[i]);
        pen.advance(roman_font::kern(kern->steps));
      }
      if (kern) kern->isKnown = true;
      pen.skip(line.skips[i]);
      pen.addLetter(items[i].letter);
      if (off != 0) lastKind = kind;
    }
  }
  for (std::size_t i = 1; i < items.size(); ++i) {
    if (!items[i].followsSpace) kernOf(items[i - 1].letter, items[i].letter).isKnown = true;
  }
}

}  // namespace silpack::reymont
