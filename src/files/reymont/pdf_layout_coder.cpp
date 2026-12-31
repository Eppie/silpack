#include "files/reymont/pdf_layout_coder.h"

#include <algorithm>
#include <cstdlib>
#include <stdexcept>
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

void PdfLayoutCoder::code(std::vector<TextBlock>& blocks) {
  std::size_t count = blocks.size();
  count = coder_.codeEvenly(static_cast<std::uint32_t>(count), 32);
  // Each block has at least one line, and each line contributes text.
  if (!count || count > text_.size() || count > coder_.limit() / sizeof(TextBlock))
    throw std::runtime_error("invalid Reymont block count");
  blocks.resize(count);
  auto linesLeft = std::min(text_.size(), coder_.limit() / sizeof(TextBlock::Line));
  std::size_t position = 0;
  for (TextBlock& block : blocks) {
    if (!block.lines.empty()) position = block.lines[0].begin;
    const auto lineCount = numbers_.codeBounded(coder_, block.lines.size(), linesLeft,
                                                 hashOf({lastLineCount_, 1}), 1);
    if (!lineCount) throw std::runtime_error("empty Reymont text block");
    linesLeft -= lineCount;
    lastLineCount_ = lineCount;
    block.lines.resize(lineCount);
    block.lines[0].begin = position;
    codeBlock(block);
    const TextBlock::Line& last = block.lines.back();
    position = last.end + (letterAt(last.end) == ' ' || letterAt(last.end) == '\n');
  }
}

void PdfLayoutCoder::codeBlock(TextBlock& block) {
  const std::size_t start = block.lines[0].begin;
  const bool startsParagraph = start == 0 || letterAt(start - 1) == '\n';
  block.isIndented =
      coder_.code(flags_, block.isIndented, {hashOf({startsParagraph, 2}), hashOf({block.lines.size(), 2})});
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
    if (line.begin >= text_.size()) throw std::runtime_error("missing Reymont line");
    codeEnd(line, width);
    if (line.end <= line.begin) throw std::runtime_error("empty Reymont line");
    codeSkips(line, width, mover.leadX());
  }
}

/// The paragraph's end comes last, unless the line would be much too wide long before.
std::vector<PdfLayoutCoder::Candidate> PdfLayoutCoder::findEnds(std::size_t begin, Length width) const {
  constexpr double kLoosest = 10.0;
  constexpr double kTightest = -1.5;
  std::vector<Candidate> candidates;
  const auto add = [&](std::size_t end, bool isHyphen, const Measure& measure) {
    const double stretch = stretchOf(measure, width);
    if (stretch <= kLoosest || isParagraphEnd(end)) candidates.push_back({end, isHyphen, stretch});
    return stretch;
  };
  Measure size;
  std::uint8_t last = 0;
  std::size_t position = begin;
  for (; !isParagraphEnd(position); ++position) {
    const std::uint8_t c = letterAt(position);
    if (c == ' ') {
      if (add(position, false, size) < kTightest) return candidates;
      size.addSpace(isCapital(last));
      last = 0;
      continue;
    }
    if (last != 0) {
      if (isLetter(last) && isLetter(c)) {
        Measure split = size;
        split.addKern(kernOf(last, '-').steps);
        split.addLetter('-');
        add(position, true, split);
      } else if (last == '-') {
        add(position, false, size);
      }
      size.addKern(kernOf(last, c).steps);
    }
    size.addLetter(c);
    last = c;
  }
  add(position, false, size);
  return candidates;
}

void PdfLayoutCoder::codeEnd(TextBlock::Line& line, Length width) {
  const std::vector<Candidate> candidates = findEnds(line.begin, width);
  const auto isActual = [&, end = line.end, isHyphen = line.isHyphenated](const Candidate& candidate) {
    return candidate.end == end && candidate.isHyphen == isHyphen;
  };
  if (coder_.code(flags_, !std::ranges::any_of(candidates, isActual), {4, 4})) {
    const auto length = line.end > line.begin ? line.end - line.begin : 0;
    line.end = line.begin + numbers_.codeBounded(coder_, length, text_.size() - line.begin, 4);
    line.isHyphenated = coder_.code(flags_, line.isHyphenated, {5, 5});
    return;
  }
  // From left to right. If none of the others is right, the last one is.
  std::size_t choice = 0;
  std::size_t nextSpace = 0;
  for (; choice + 1 < candidates.size(); ++choice) {
    nextSpace = std::max(nextSpace, choice + 1);
    while (candidates[nextSpace].isHyphen) ++nextSpace;
    if (codeIsEnd(candidates[choice], candidates[nextSpace].stretch, isActual(candidates[choice]))) break;
  }
  line.end = candidates[choice].end;
  line.isHyphenated = candidates[choice].isHyphen;
  lastStretch_ = isParagraphEnd(line.end) ? 0.0 : candidates[choice].stretch;
  wasHyphenated_ = line.isHyphenated;
}

bool PdfLayoutCoder::codeIsEnd(const Candidate& candidate, double nextStretch, bool isActual) {
  const std::uint64_t level = levelOf(candidate.stretch) << 1 | candidate.isHyphen;
  const std::uint64_t nextLevel = levelOf(nextStretch);
  const std::uint8_t before = letterAt(candidate.end - 1);
  const std::uint8_t after = letterAt(candidate.end);
  const std::uint8_t afterThat = letterAt(candidate.end + 1);
  std::uint64_t syllable = 0;
  std::uint64_t letters = before;
  if (candidate.isHyphen) {
    syllable = hashOf({kindOfLetter(letterAt(candidate.end - 2)), kindOfLetter(before), kindOfLetter(after),
                       kindOfLetter(afterThat)});
    letters = hashOf({before, after, afterThat});
  }
  return coder_.code(
      ends_, isActual,
      {hashOf({level, nextLevel}), hashOf({level, syllable}), hashOf({level, nextLevel, syllable}),
       hashOf({level, levelOf(lastStretch_), wasHyphenated_}), hashOf({level / 8, letters})});
}

void PdfLayoutCoder::codeSkips(TextBlock::Line& line, Length width, Length lead) {
  const LineSource source(std::string_view(text_).substr(line.begin, line.end - line.begin),
                          line.isHyphenated);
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
  const Spacing spacing = isFinal ? spacingOfLastLine(size, width) : justify(size, width);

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
  const bool isSurprise = coder_.code(flags_, line.skips != expected, {hasNews, hashOf({hasNews, isFinal})});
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
