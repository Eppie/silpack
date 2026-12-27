#include "files/mozilla/charset_tables.h"

#include <algorithm>
#include <array>
#include <numeric>
#include <optional>
#include <utility>

#include "core/hash.h"
#include "core/symbols/blended_symbol_model.h"
#include "files/mozilla/guessed_number.h"
#include "files/mozilla/object_file.h"

namespace silpack::mozilla {
namespace {

using std::uint16_t;
using std::uint32_t;
using std::uint64_t;

constexpr std::size_t kCharacters = 0x10000;
constexpr uint16_t kNothing = 0xFFFF;  // these two stand for characters that do not exist
constexpr uint16_t kReplacement = 0xFFFD;

bool isNothing(uint16_t value) { return value == kNothing || value == kReplacement; }

struct Range {
  enum Kind : uint32_t { kShift, kList, kSingle, kKinds };
  uint32_t kind = kShift;
  uint16_t first = 0;
  uint16_t last = 0;
  uint16_t target = 0;  // the value for the first character, or its position in the list
};

struct Table {
  bool hasExtraWord = false;  // after the kinds of the ranges
  std::vector<Range> ranges;
  std::vector<uint16_t> list;
};

// A table starts with the number of ranges, and the positions of the three parts that follow. All
// numbers have 2 bytes, but the kinds only have 4 bits.
constexpr std::size_t kHeaderWords = 4;
constexpr std::size_t kKindsPerWord = 4;

Bytes toBytes(const Table& table) {
  const std::size_t count = table.ranges.size();
  const std::size_t rangeStart =
      kHeaderWords + (count + kKindsPerWord - 1) / kKindsPerWord + table.hasExtraWord;
  const std::size_t listStart = rangeStart + 3 * count;
  Bytes bytes(2 * (listStart + table.list.size()));
  const auto put = [&](std::size_t word, std::size_t value) {
    writeNumber(bytes, 2 * word, 2, value & 0xFFFF);
  };
  put(0, count);
  put(1, kHeaderWords);
  put(2, rangeStart);
  put(3, listStart);
  for (std::size_t i = 0; i < count; ++i) {
    const Range& range = table.ranges[i];
    const std::size_t word = kHeaderWords + i / kKindsPerWord;
    put(word, readNumber(bytes, 2 * word, 2) | range.kind << 4 * (i % kKindsPerWord));
    put(rangeStart + 3 * i, range.first);
    put(rangeStart + 3 * i + 1, range.last);
    put(rangeStart + 3 * i + 2, range.target);
  }
  for (std::size_t i = 0; i < table.list.size(); ++i) put(listStart + i, table.list[i]);
  return bytes;
}

/// Reads the table that `bytes` starts with, if there is one.
std::optional<Table> readTable(ByteView bytes) {
  const auto word = [&](std::size_t i) { return static_cast<std::size_t>(readNumber(bytes, 2 * i, 2)); };
  if (bytes.size() < 2 * kHeaderWords || word(1) != kHeaderWords) return std::nullopt;
  const std::size_t count = word(0);
  const std::size_t rangeStart = word(2);
  const std::size_t listStart = word(3);
  const std::size_t kindWords = (count + kKindsPerWord - 1) / kKindsPerWord;
  if (count == 0 || rangeStart < kHeaderWords + kindWords || rangeStart > kHeaderWords + kindWords + 1)
    return std::nullopt;
  if (listStart != rangeStart + 3 * count || 2 * listStart > bytes.size()) return std::nullopt;
  Table table{.hasExtraWord = rangeStart != kHeaderWords + kindWords, .ranges = {}, .list = {}};
  std::size_t length = 0;
  for (std::size_t i = 0; i < count; ++i) {
    const std::size_t at = rangeStart + 3 * i;
    const Range range{
        .kind = static_cast<uint32_t>(word(kHeaderWords + i / kKindsPerWord) >> 4 * (i % kKindsPerWord) & 15),
        .first = static_cast<uint16_t>(word(at)),
        .last = static_cast<uint16_t>(word(at + 1)),
        .target = static_cast<uint16_t>(word(at + 2))};
    if (range.kind >= Range::kKinds || (range.kind != Range::kSingle && range.last < range.first))
      return std::nullopt;
    if (range.kind == Range::kList)
      length = std::max<std::size_t>(length, range.target + range.last - range.first + 1);
    table.ranges.push_back(range);
  }
  if (2 * (listStart + length) > bytes.size()) return std::nullopt;
  for (std::size_t i = 0; i < length; ++i) table.list.push_back(static_cast<uint16_t>(word(listStart + i)));
  const Bytes again = toBytes(table);
  return std::equal(again.begin(), again.end(), bytes.begin()) ? std::optional(std::move(table))
                                                               : std::nullopt;
}

// What is known from a table: which character stands for which.
struct Relation {
  std::vector<uint16_t> forward = std::vector<uint16_t>(kCharacters, kNothing);
  std::vector<uint16_t> backward = std::vector<uint16_t>(kCharacters, kNothing);

  void add(std::size_t character, uint16_t value) {
    if (isNothing(value) || character >= kCharacters) return;
    forward[character] = value;
    backward[value] = static_cast<uint16_t>(character);
  }
};

}  // namespace

std::vector<CharsetTable> takeCharsetTables(Bytes& bytes) {
  std::vector<CharsetTable> tables;
  Bytes rest;
  std::size_t before = 0;
  constexpr std::size_t kMaxTables = 0xFFFF;
  for (std::size_t i = 0; i < bytes.size();) {
    const auto table = tables.size() < kMaxTables ? readTable(ByteView(bytes).subspan(i)) : std::nullopt;
    const std::size_t size = table ? toBytes(*table).size() : std::min<std::size_t>(2, bytes.size() - i);
    const auto start = bytes.begin() + static_cast<std::ptrdiff_t>(i);
    const auto end = start + static_cast<std::ptrdiff_t>(size);
    if (table) {
      tables.push_back({before, Bytes(start, end)});
      before = 0;
    } else {
      rest.insert(rest.end(), start, end);
      before += size;
    }
    i += size;
  }
  bytes = std::move(rest);
  return tables;
}

void putCharsetTables(Bytes& bytes, const std::vector<CharsetTable>& tables) {
  Bytes all;
  auto next = bytes.begin();
  for (const CharsetTable& table : tables) {
    const auto end = next + static_cast<std::ptrdiff_t>(
                                std::min(table.before, static_cast<std::size_t>(bytes.end() - next)));
    all.insert(all.end(), next, end);
    all.insert(all.end(), table.bytes.begin(), table.bytes.end());
    next = end;
  }
  all.insert(all.end(), next, bytes.end());
  bytes = std::move(all);
}

Bytes reverseGrids(const std::vector<CharsetTable>& tables) {
  // In JIS and several other encodings, each byte of a code lies in 0x21..0x7e.
  constexpr std::size_t kSide = 94;
  Bytes examples;
  for (const CharsetTable& packed : tables) {
    const auto table = readTable(packed.bytes);
    if (!table) continue;
    std::vector<uint16_t> grid(kSide * kSide, kReplacement);
    std::size_t used = 0, outside = 0;
    for (const auto& range : table->ranges) {
      const std::size_t end = range.kind == Range::kSingle ? range.first : range.last;
      for (std::size_t c = range.first; c <= end; ++c) {
        const std::size_t at = range.target + c - range.first;
        const auto code = range.kind == Range::kList ? table->list[at] : static_cast<uint16_t>(at);
        if (isNothing(code)) continue;
        const std::size_t row = (code >> 8) - 0x21u;
        const std::size_t column = (code & 255u) - 0x21u;
        if (row < kSide && column < kSide) {
          grid[row * kSide + column] = static_cast<uint16_t>(c);
          ++used;
        } else {
          ++outside;
        }
      }
    }
    if (used < 1024 || outside > used / 8) continue;
    for (const uint16_t c : grid) {
      examples.push_back(static_cast<std::uint8_t>(c));
      examples.push_back(static_cast<std::uint8_t>(c >> 8));
    }
  }
  return examples;
}

namespace {

// GBK has 126 rows (lead bytes 81..fe) and a slot for every trail byte
// 40..fe, including the unused 7f. The extension fills in the Han characters
// missing from the original GB 2312 rectangle, in Unicode order.
constexpr std::size_t kGbkColumns = 191;
constexpr std::size_t kGbkSize = 2 * 126 * kGbkColumns;
constexpr std::size_t kFirstHan = 0x4e00, kLastHan = 0x9fa5;

void maskExtension(Bytes& data, std::size_t start) {
  std::array<bool, kLastHan - kFirstHan + 1> used{};
  const auto offset = [start](int row, int column) {
    return start +
           2 * (static_cast<std::size_t>(row - 0x81) * kGbkColumns + static_cast<std::size_t>(column - 0x40));
  };
  for (int row = 0xa1; row <= 0xf7; ++row) {
    for (int column = 0xa1; column <= 0xfe; ++column) {
      const auto value = readNumber(data, offset(row, column), 2);
      if (value >= kFirstHan && value <= kLastHan) used[value - kFirstHan] = true;
    }
  }
  std::size_t next = 0;
  for (int row = 0x81; row <= 0xfe; ++row) {
    if (row >= 0xa1 && row < 0xaa) continue;
    for (int column = 0x40; column <= (row < 0xa1 ? 0xfe : 0xa0); ++column) {
      if (column == 0x7f) continue;
      while (next < used.size() && used[next]) ++next;
      if (next == used.size()) return;
      const auto at = offset(row, column);
      writeNumber(data, at, 2, readNumber(data, at, 2) ^ (kFirstHan + next++));
    }
  }
}

// The character detector has arrays of frequency ranks. Many successive
// ranks are ties broken by character number. Invert each table, then count
// how many unused characters separate successive ranks in cyclic order.
// When two encodings cover the same alphabet, the first table gives a
// better ordering for the second.
constexpr std::size_t kRanks = 8192;
constexpr std::size_t kMinRanks = 2048;
using RankOrder = std::vector<uint16_t>;

RankOrder initialOrder(const std::vector<RankOrder>& earlier, std::size_t size) {
  for (const auto& order : earlier) {
    if (order.size() == size) return order;
  }
  RankOrder natural(size);
  std::iota(natural.begin(), natural.end(), uint16_t{0});
  return natural;
}

void prepareRanks(Bytes& data) {
  std::size_t start = 4;
  Bytes tables;
  std::vector<RankOrder> earlier;
  std::size_t position = 0;
  while (start + 2 * kMinRanks <= data.size()) {
    if (tables.empty()) {
      if (readNumber(data, start - 4, 4) != 0 || readNumber(data, start, 2) == 0) {
        start += 2;
        continue;
      }
      position = start;
    }
    std::array<uint16_t, kRanks> index{};
    std::size_t n = 0;
    while (position + 2 * n + 2 <= data.size()) {
      const auto rank = readNumber(data, position + 2 * n, 2);
      if (rank >= kRanks || index[rank]) break;
      index[rank] = static_cast<uint16_t>(++n);
    }
    if (n < kMinRanks) {
      if (!tables.empty()) break;
      start += 2;
      continue;
    }
    RankOrder remaining = initialOrder(earlier, n);
    RankOrder& order = earlier.emplace_back();
    const auto offset = tables.size();
    tables.resize(offset + 2 + 4 * n);
    writeNumber(tables, offset, 2, n);
    std::size_t cursor = 0, expected = 0;
    for (std::size_t r = 0; r < kRanks; ++r) {
      if (!index[r]) continue;
      const auto item = static_cast<uint16_t>(index[r] - 1);
      const auto it = std::find(remaining.begin(), remaining.end(), item);
      const auto at = static_cast<std::size_t>(it - remaining.begin());
      const auto skip = (at + remaining.size() - cursor) % remaining.size();
      const auto i = order.size();
      writeNumber(tables, offset + 2 + 2 * i, 2, r - expected);
      tables[offset + 2 + 2 * n + i] = static_cast<std::uint8_t>(skip >> 8);
      tables[offset + 2 + 3 * n + i] = static_cast<std::uint8_t>(skip);
      order.push_back(item);
      remaining.erase(it);
      cursor = at;
      expected = r + 1;
    }
    position += 2 * n;
  }
  if (tables.empty())
    start = data.size();
  else {
    tables.resize(tables.size() + 2);  // zero ends the list
    data.erase(data.begin() + static_cast<std::ptrdiff_t>(start),
               data.begin() + static_cast<std::ptrdiff_t>(position));
    data.insert(data.begin() + static_cast<std::ptrdiff_t>(start), tables.begin(), tables.end());
  }
  data.resize(data.size() + 4);
  writeNumber(data, data.size() - 4, 4, start);
}

void restoreRanks(Bytes& data) {
  if (data.size() < 4) return;
  const auto start = readNumber(data, data.size() - 4, 4);
  data.resize(data.size() - 4);
  if (start >= data.size()) return;
  std::size_t position = start;
  std::vector<RankOrder> earlier;
  Bytes tables;
  while (position + 2 <= data.size()) {
    const auto n = readNumber(data, position, 2);
    position += 2;
    if (n == 0) break;
    if (n > kRanks || position + 4 * n > data.size()) return;
    RankOrder remaining = initialOrder(earlier, n);
    RankOrder& order = earlier.emplace_back();
    const auto offset = tables.size();
    tables.resize(offset + 2 * n);
    std::size_t cursor = 0, expected = 0;
    for (std::size_t i = 0; i < n; ++i) {
      const auto rank = expected + readNumber(data, position + 2 * i, 2);
      const std::size_t skip = 256u * data[position + 2 * n + i] + data[position + 3 * n + i];
      cursor = (cursor + skip) % remaining.size();
      order.push_back(remaining[cursor]);
      writeNumber(tables, offset + 2u * remaining[cursor], 2, rank);
      remaining.erase(remaining.begin() + static_cast<std::ptrdiff_t>(cursor));
      expected = rank + 1;
    }
    position += 4 * n;
  }
  data.erase(data.begin() + static_cast<std::ptrdiff_t>(start),
             data.begin() + static_cast<std::ptrdiff_t>(position));
  data.insert(data.begin() + static_cast<std::ptrdiff_t>(start), tables.begin(), tables.end());
}

}  // namespace

void prepareData(Bytes& data) {
  prepareRanks(data);
  std::size_t start = 0;
  for (; start + kGbkSize <= data.size(); start += 2) {
    const auto first = readNumber(data, start, 2);
    if (first < kFirstHan || first > kFirstHan + 64) continue;
    bool matches = true;
    for (std::size_t i = 0; i < 16; ++i) {
      if (readNumber(data, start + 2 * (kGbkColumns * i + 63), 2) != kReplacement) {
        matches = false;
        break;
      }
    }
    if (matches) break;
  }
  if (start + kGbkSize <= data.size())
    maskExtension(data, start);
  else
    start = data.size();
  data.resize(data.size() + 4);
  writeNumber(data, data.size() - 4, 4, start);
}

void restoreData(Bytes& data) {
  if (data.size() < 4) return;
  const auto start = readNumber(data, data.size() - 4, 4);
  data.resize(data.size() - 4);
  if (start + kGbkSize <= data.size()) maskExtension(data, start);
  restoreRanks(data);
}

struct CharsetCoder::Models {
  // A way to guess the value for a character from one of the earlier tables.
  struct Source {
    const std::vector<uint16_t>* values = nullptr;
    int score = 0;  // rises when it is right, and falls when it is wrong
    uint32_t streak = 0;
  };

  static constexpr std::size_t kGuesses = 5;
  static constexpr std::size_t kContexts = 12;

  GuessedNumber positions{{.guesses = 1, .contexts = 1}};
  GuessedNumber counts{{.guesses = 1, .contexts = 1}};
  GuessedNumber firsts{{.guesses = 3, .contexts = 3}};
  GuessedNumber lasts{{.guesses = 4, .contexts = 3}};
  GuessedNumber targets{{.guesses = 3, .contexts = 2}};
  BlendedSymbolModel kinds{{.bits = 2, .contexts = 5, .hints = 0, .aspects = {}, .tableBits = 14}};
  std::array<BlendedSymbolModel, 2> values{
      BlendedSymbolModel(
          {.bits = 8, .contexts = kContexts, .hints = kGuesses, .aspects = {64, 64, 256}, .tableBits = 18}),
      BlendedSymbolModel(
          {.bits = 8, .contexts = kContexts, .hints = kGuesses, .aspects = {64, 64, 256}, .tableBits = 18})};
  std::vector<std::unique_ptr<Relation>> relations;

  // About the current table.
  std::vector<Source> sources;
  uint16_t previous = 0;  // the last value that is a character
  uint16_t beforePrevious = 0;
  uint32_t holes = 0;  // for the latest values: whether they stand for nothing
  uint32_t steps = 0;  // the same: whether they are one more than the previous one
  uint16_t nothing = kReplacement;

  void begin() {
    sources.clear();
    for (const auto& relation : relations) {
      sources.push_back({&relation->backward});
      sources.push_back({&relation->forward});
    }
    previous = beforePrevious = 0;
    holes = steps = 0;
  }

  const Source* best() const {
    const auto found = std::ranges::max_element(sources, {}, &Source::score);
    return found == sources.end() ? nullptr : &*found;
  }

  uint16_t codeValue(SymbolCoder& coder, uint16_t value, uint16_t character);
  void codeTable(SymbolCoder& coder, Table& table);
};

uint16_t CharsetCoder::Models::codeValue(SymbolCoder& coder, uint16_t value, uint16_t character) {
  // The two best sources that know about the character.
  std::array<const Source*, 2> top{};
  std::size_t knownIn = 0;
  for (const Source& source : sources) {
    knownIn += (*source.values)[character] != kNothing;
    if (top[0] == nullptr || source.score > top[0]->score) {
      top[1] = top[0];
      top[0] = &source;
    } else if (top[1] == nullptr || source.score > top[1]->score) {
      top[1] = &source;
    }
  }
  std::array<std::pair<uint16_t, std::size_t>, kGuesses> guesses{};
  std::array<bool, kGuesses> hasGuess{};
  for (std::size_t i = 0; i < 2; ++i) {
    if (top[i] == nullptr) continue;
    const uint16_t guess = (*top[i]->values)[character];
    guesses[i] = {guess == kNothing ? nothing : guess, std::min<uint32_t>(top[i]->streak, 31) * 4 +
                                                           std::size_t{guess == kNothing} * 2 +
                                                           (top[i]->score > 20)};
    hasGuess[i] = true;
  }
  guesses[2] = {static_cast<uint16_t>(previous + 1), steps & 63};
  guesses[3] = {nothing, (holes & 15) * 16 + std::min<std::size_t>(knownIn, 15)};
  // In another character set, the characters may follow each other in the same way.
  if (top[0] != nullptr) {
    for (const auto& relation : relations) {
      const uint16_t there = relation->backward[previous];
      if (there == kNothing || there + 1u >= kCharacters) continue;
      if (const uint16_t next = relation->forward[there + 1u]; next != kNothing) {
        guesses[4] = {next, steps & 63};
        hasGuess[4] = true;
      }
    }
  }
  hasGuess[2] = hasGuess[3] = true;

  const uint64_t expected = hasGuess[0] ? guesses[0].first : 0;
  uint32_t coded = 0;
  for (std::size_t part = 0; part < 2; ++part) {
    std::array<Hint, kGuesses> hints;
    for (std::size_t i = 0; i < kGuesses; ++i) {
      if (!hasGuess[i]) continue;
      if (part == 0) hints[i] = {guesses[i].first >> 8, guesses[i].second};
      if (part == 1 && guesses[i].first >> 8 == static_cast<int>(coded))
        hints[i] = {guesses[i].first & 0xFF, guesses[i].second};
    }
    const uint64_t high = previous >> 8;
    const uint64_t low = part == 1 && high == coded ? (previous & 0xFFu) : 256;
    const std::array<std::optional<uint64_t>, kContexts> contexts = {
        hashOf({coded, part}),
        hashOf({coded, high, low}),
        hashOf({coded, high, low >> 3}),
        hashOf({coded, high, low >> 5, holes & 3}),
        hashOf({coded, uint64_t{character} >> 8}),
        hashOf({coded, uint64_t{character} >> 5}),
        hashOf({coded, uint64_t{character} & 0xFF, high}),
        hashOf({coded, high, uint64_t{beforePrevious} >> 8}),
        hashOf({coded, expected}),
        hashOf({coded, high, holes & 0xFF}),
        hashOf({coded, knownIn, holes & 7}),
        hashOf({coded, previous})};
    const std::array<std::size_t, 3> aspects = {
        hasGuess[0] ? std::min<uint32_t>(top[0]->streak, 31) * 2 + (expected == nothing) : 0, steps & 63,
        holes & 255};
    values[part].begin(contexts, hints, aspects);
    coded = coded << 8 | coder.codeWith(values[part], part == 0 ? value >> 8 : value & 0xFFu);
  }

  value = static_cast<uint16_t>(coded);
  for (Source& source : sources) {
    const uint16_t guess = (*source.values)[character];
    const bool isRight = guess == value || (guess == kNothing && isNothing(value));
    source.streak = isRight ? source.streak + 1 : 0;
    if (guess != kNothing || !isNothing(value))
      source.score = std::clamp(source.score + (isRight ? 1 : guess == kNothing ? -1 : -2), -20, 100);
  }
  holes = holes << 1 | isNothing(value);
  if (isNothing(value)) {
    nothing = value;
  } else {
    steps = steps << 1 | (value == previous + 1);
    beforePrevious = previous;
    previous = value;
  }
  return value;
}

void CharsetCoder::Models::codeTable(SymbolCoder& coder, Table& table) {
  begin();
  table.hasExtraWord = coder.codeEvenly(table.hasExtraWord, 1) != 0;
  table.ranges.resize(counts.code(coder, table.ranges.size(), 2, {}, {0}));
  auto relation = std::make_unique<Relation>();
  Range last{.kind = Range::kKinds};
  std::size_t used = 0;  // of the list
  uint32_t recentKinds = 0;
  std::vector<char> isKnown(table.list.size());
  for (Range& range : table.ranges) {
    const Source* guide = best();
    const auto expected = [&](std::size_t character) -> std::optional<uint16_t> {
      if (guide == nullptr || guide->score <= 0 || character >= kCharacters) return std::nullopt;
      const uint16_t value = (*guide->values)[character];
      return value == kNothing ? std::nullopt : std::optional(value);
    };
    const std::array<std::optional<uint64_t>, 5> contexts = {
        hashOf({0}), hashOf({recentKinds & 3}), hashOf({recentKinds & 15}), hashOf({recentKinds & 255}),
        hashOf({recentKinds & 0xFFFF})};
    kinds.begin(contexts, {}, {});
    range.kind = coder.codeWith(kinds, range.kind);
    recentKinds = recentKinds << 2 | range.kind;

    const std::size_t after = last.kind == Range::kKinds ? 0 : last.last + std::size_t{1};
    std::size_t next = after;
    while (next < kCharacters && !expected(next)) ++next;
    range.first = static_cast<uint16_t>(
        firsts.code(coder, range.first, 2,
                    {next < kCharacters ? std::optional<uint64_t>(next) : std::nullopt, after, after + 1},
                    {range.kind, hashOf({range.kind, last.kind}), recentKinds & 63}));

    // A range may end where the characters or their values have a gap.
    std::size_t runEnd = range.first;
    while (expected(runEnd + 1)) ++runEnd;
    std::size_t shiftEnd = range.first;
    while (expected(shiftEnd) && expected(shiftEnd + 1) == *expected(shiftEnd) + 1) ++shiftEnd;
    range.last = static_cast<uint16_t>(lasts.code(
        coder, range.last, 2,
        {range.kind == Range::kSingle ? std::optional<uint64_t>(range.first) : std::nullopt,
         range.kind == Range::kShift ? shiftEnd : runEnd, range.kind == Range::kShift ? runEnd : shiftEnd, 0},
        {range.kind, hashOf({range.kind, runEnd == range.first, shiftEnd == range.first}),
         recentKinds & 63}));
    const auto value = expected(range.first);
    range.target =
        static_cast<uint16_t>(targets.code(coder, range.target, 2,
                                           {range.kind == Range::kList ? std::optional<uint64_t>(used)
                                            : value                    ? std::optional<uint64_t>(*value)
                                                                       : std::nullopt,
                                            last.target + (last.last - last.first) + uint64_t{1}, used},
                                           {range.kind, hashOf({range.kind, last.kind})}));

    const std::size_t length = range.kind == Range::kSingle || range.last < range.first
                                   ? 1
                                   : range.last - range.first + std::size_t{1};
    if (range.kind != Range::kList) {
      for (std::size_t i = 0; i < length; ++i)
        relation->add(range.first + i, static_cast<uint16_t>(range.target + i));
      for (Source& source : sources)
        source.score =
            std::clamp(source.score + ((*source.values)[range.first] == range.target ? 1 : -1), -20, 100);
    } else {
      used = std::max(used, range.target + length);
      if (table.list.size() < used) table.list.resize(used);
      isKnown.resize(table.list.size());
      for (std::size_t i = 0; i < length; ++i) {
        uint16_t& entry = table.list[range.target + i];
        if (!isKnown[range.target + i])
          entry = codeValue(coder, entry, static_cast<uint16_t>(range.first + i));
        isKnown[range.target + i] = 1;
        relation->add(range.first + i, entry);
      }
    }
    last = range;
  }
  // The end of the list follows from the ranges, but there can be entries that no range uses.
  for (std::size_t i = 0; i < table.list.size(); ++i) {
    if (!isKnown[i]) table.list[i] = codeValue(coder, table.list[i], 0);
  }
  // Shift-JIS packs two consecutive JIS rows into one lead byte. Offer the
  // unpacked codes too when predicting later tables for the same alphabet.
  auto jis = std::make_unique<Relation>();
  std::size_t converted = 0, others = 0;
  for (std::size_t i = 0; i < kCharacters; ++i) {
    const auto value = relation->forward[i];
    if (isNothing(value)) continue;
    const int lead = value >> 8, trail = value & 255;
    if (((lead >= 0x81 && lead <= 0x9f) || (lead >= 0xe0 && lead <= 0xef)) && trail >= 0x40 &&
        trail <= 0xfc && trail != 0x7f) {
      const int row = (lead - (lead >= 0xe0 ? 0xc1 : 0x81)) * 2 + 0x21 + (trail >= 0x9f);
      const int col = trail - (trail >= 0x9f ? 0x7e : trail > 0x7f ? 0x20 : 0x1f);
      jis->add(i, static_cast<uint16_t>(row * 256 + col));
      ++converted;
    } else {
      ++others;
    }
  }
  if (converted > 1024 && converted > 4 * others) relations.push_back(std::move(jis));
  relations.push_back(std::move(relation));
}

CharsetCoder::CharsetCoder(SymbolCoder& coder) : coder_(coder), models_(std::make_unique<Models>()) {}
CharsetCoder::~CharsetCoder() = default;

void CharsetCoder::code(std::vector<CharsetTable>& tables) {
  tables.resize(models_->counts.code(coder_, tables.size(), 2, {}, {1}));
  for (CharsetTable& table : tables) {
    table.before = models_->positions.code(coder_, table.before, 4, {0}, {0});
    Table contents = readTable(table.bytes).value_or(Table());
    models_->codeTable(coder_, contents);
    table.bytes = toBytes(contents);
  }
}

}  // namespace silpack::mozilla
