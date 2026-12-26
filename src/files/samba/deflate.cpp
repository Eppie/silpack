#include "files/samba/deflate.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <numeric>
#include <span>
#include <utility>
#include <vector>

namespace silpack::samba {
namespace {

// The format: https://www.rfc-editor.org/rfc/rfc1951

constexpr std::size_t kMinMatch = 3;
constexpr std::size_t kMaxMatch = 258;
constexpr std::uint32_t kEndOfBlock = 256;
constexpr std::size_t kLiterals = 286;  // bytes, the end of the block, and lengths of matches
constexpr std::size_t kDistances = 30;
constexpr int kMaxCodeLength = 15;

constexpr std::array<std::uint16_t, 29> kLengthBase = {3,  4,  5,  6,  7,  8,  9,  10, 11,  13,  15,  17,  19,  23, 27,
                                                       31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
constexpr std::array<std::uint8_t, 29> kLengthExtra = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2,
                                                       2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
constexpr std::array<std::uint16_t, 30> kDistanceBase = {1,   2,   3,   4,   5,   7,    9,    13,   17,   25,
                                                         33,  49,  65,  97,  129, 193,  257,  385,  513,  769,
                                                         1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
constexpr std::array<std::uint8_t, 30> kDistanceExtra = {0, 0, 0, 0, 1, 1, 2, 2,  3,  3,  4,  4,  5,  5,  6,
                                                         6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};

// The lengths of the codes are themselves coded. These stand for repeats.
constexpr std::uint32_t kRepeatLast = 16;       // 3 to 6 times
constexpr std::uint32_t kRepeatZero = 17;       // 3 to 10 times
constexpr std::uint32_t kRepeatZeroLong = 18;   // 11 to 138 times
constexpr std::size_t kLengthSymbols = 19;
constexpr std::array<std::uint8_t, 3> kRepeatExtra = {2, 3, 7};
constexpr std::array<std::uint8_t, 3> kRepeatBase = {3, 3, 11};
constexpr std::array<std::uint8_t, kLengthSymbols> kLengthOrder = {16, 17, 18, 0, 8,  7, 9,  6, 10, 5,
                                                                   11, 4,  12, 3, 13, 2, 14, 1, 15};

enum BlockKind : std::uint32_t { kStored, kFixed, kDynamic };

using Lengths = std::vector<std::uint8_t>;  // of the code of each symbol; 0 if it has none

const Lengths& fixedLiterals() {
  static const Lengths kLengths = [] {
    Lengths lengths(288, 8);
    std::fill(lengths.begin() + 144, lengths.begin() + 256, std::uint8_t{9});
    std::fill(lengths.begin() + 256, lengths.begin() + 280, std::uint8_t{7});
    return lengths;
  }();
  return kLengths;
}
const Lengths& fixedDistances() {
  static const Lengths kLengths(kDistances, 5);
  return kLengths;
}

/// The first code of each length.
std::array<std::uint32_t, kMaxCodeLength + 2> firstCodes(const Lengths& lengths) {
  std::array<std::uint32_t, kMaxCodeLength + 2> count{}, first{};
  for (const std::uint8_t length : lengths) ++count[length];
  count[0] = 0;
  for (std::size_t i = 1; i < first.size(); ++i) first[i] = (first[i - 1] + count[i - 1]) * 2;
  return first;
}

std::uint32_t checksum(ByteView content) {
  std::uint32_t a = 1, b = 0;
  for (const std::uint8_t byte : content) {
    a = (a + byte) % 65521;
    b = (b + a) % 65521;
  }
  return b << 16 | a;
}

// ---- Unpacking ----

struct EndOfInput {};

class BitReader {
 public:
  explicit BitReader(ByteView input) : input_(input) {}

  std::uint32_t bits(int count) {
    std::uint32_t result = 0;
    for (int i = 0; i < count; ++i) {
      if (position_ / 8 >= input_.size()) throw EndOfInput{};
      result |= (input_[position_ / 8] >> (position_ % 8) & 1u) << i;
      ++position_;
    }
    return result;
  }
  void skipToByte() { position_ = (position_ + 7) / 8 * 8; }
  std::size_t bytes() const { return (position_ + 7) / 8; }

 private:
  ByteView input_;
  std::size_t position_ = 0;
};

class SymbolReader {
 public:
  explicit SymbolReader(const Lengths& lengths) : first_(firstCodes(lengths)) {
    for (std::size_t length = 1; length <= kMaxCodeLength; ++length) {
      starts_[length] = symbols_.size();
      for (std::uint32_t i = 0; i < lengths.size(); ++i) {
        if (lengths[i] == length) symbols_.push_back(i);
      }
    }
    starts_[kMaxCodeLength + 1] = symbols_.size();
  }

  std::uint32_t read(BitReader& input) const {
    std::uint32_t code = 0;
    for (std::size_t length = 1; length <= kMaxCodeLength; ++length) {
      code = code << 1 | input.bits(1);
      const std::size_t count = starts_[length + 1] - starts_[length];
      if (code >= first_[length] && code - first_[length] < count) return symbols_[starts_[length] + code - first_[length]];
    }
    throw EndOfInput{};
  }

 private:
  std::array<std::uint32_t, kMaxCodeLength + 2> first_;
  std::array<std::size_t, kMaxCodeLength + 2> starts_{};
  std::vector<std::uint32_t> symbols_;  // by length, then value
};

std::pair<SymbolReader, SymbolReader> readCodes(BitReader& input) {
  const std::size_t literals = input.bits(5) + 257;
  const std::size_t distances = input.bits(5) + 1;
  const std::size_t count = input.bits(4) + 4;
  Lengths ofLengths(kLengthSymbols);
  for (std::size_t i = 0; i < count; ++i) ofLengths[kLengthOrder[i]] = static_cast<std::uint8_t>(input.bits(3));
  const SymbolReader reader(ofLengths);
  Lengths lengths;
  while (lengths.size() < literals + distances) {
    const std::uint32_t symbol = reader.read(input);
    if (symbol < kRepeatLast) {
      lengths.push_back(static_cast<std::uint8_t>(symbol));
      continue;
    }
    if (symbol == kRepeatLast && lengths.empty()) throw EndOfInput{};
    const std::uint8_t value = symbol == kRepeatLast ? lengths.back() : std::uint8_t{0};
    lengths.insert(lengths.end(), kRepeatBase[symbol - 16] + input.bits(kRepeatExtra[symbol - 16]), value);
  }
  const auto middle = lengths.begin() + static_cast<std::ptrdiff_t>(literals);
  return {SymbolReader(Lengths(lengths.begin(), middle)), SymbolReader(Lengths(middle, lengths.end()))};
}

void readBlock(BitReader& input, const SymbolReader& literals, const SymbolReader& distances, Bytes& output) {
  for (;;) {
    const std::uint32_t symbol = literals.read(input);
    if (symbol == kEndOfBlock) return;
    if (symbol < kEndOfBlock) {
      output.push_back(static_cast<std::uint8_t>(symbol));
      continue;
    }
    if (symbol >= kLiterals) throw EndOfInput{};
    const std::size_t length = kLengthBase[symbol - 257] + input.bits(kLengthExtra[symbol - 257]);
    const std::uint32_t slot = distances.read(input);
    const std::size_t distance = kDistanceBase[slot] + input.bits(kDistanceExtra[slot]);
    if (distance > output.size()) throw EndOfInput{};
    for (std::size_t i = 0; i < length; ++i) output.push_back(output[output.size() - distance]);
  }
}

Bytes readBlocks(BitReader& input) {
  Bytes output;
  for (bool last = false; !last;) {
    last = input.bits(1);
    const std::uint32_t kind = input.bits(2);
    if (kind == kStored) {
      input.skipToByte();
      const std::uint32_t size = input.bits(16);
      if ((input.bits(16) ^ size) != 0xFFFF) throw EndOfInput{};
      for (std::uint32_t i = 0; i < size; ++i) output.push_back(static_cast<std::uint8_t>(input.bits(8)));
    } else if (kind == kFixed) {
      readBlock(input, SymbolReader(fixedLiterals()), SymbolReader(fixedDistances()), output);
    } else if (kind == kDynamic) {
      const auto [literals, distances] = readCodes(input);
      readBlock(input, literals, distances, output);
    } else {
      throw EndOfInput{};
    }
  }
  return output;
}

// ---- Packing ----

// A byte, or a repeat of what came `distance` bytes before.
struct Token {
  std::uint16_t distance = 0;  // 0 for a byte
  std::uint16_t value = 0;     // the byte, or the length of the repeat
};

struct Effort {
  bool isLazy;            // whether to see if the next byte starts a longer match
  std::size_t good;       // with a match of this length, do not try as hard to improve on it
  std::size_t lazyLimit;  // with a match of this length, do not try at all. If not lazy, the
                          // longest match whose insides can be matched later
  std::size_t nice;       // stop searching at this length
  int tries;
};
constexpr Effort kLowEffort = {false, 4, 4, 8, 4};     // level 1
constexpr Effort kUsualEffort = {true, 8, 16, 128, 128};  // level 6

// Finds repeats by looking through earlier places with the same three bytes, latest first.
class MatchFinder {
 public:
  MatchFinder(ByteView data, const Effort& effort) : data_(data), effort_(effort), latest_(kHashes), previous_(data.size()) {}

  struct Match {
    std::size_t length = 0;
    std::size_t start = 0;
  };

  /// Makes `position` available for later matches. Returns the latest place before it that
  /// has the same hash, or 0.
  std::size_t insert(std::size_t position) {
    if (position + kMinMatch > data_.size()) return 0;
    const std::size_t hash =
        (std::size_t{data_[position]} << 10 ^ std::size_t{data_[position + 1]} << 5 ^ data_[position + 2]) % kHashes;
    previous_[position] = latest_[hash];
    latest_[hash] = static_cast<std::uint32_t>(position);
    return previous_[position];
  }

  static bool isInReach(std::size_t candidate, std::size_t position) {
    return candidate != 0 && position - candidate <= kMaxDistance;
  }

  /// Looks for a match longer than `best.length`, and otherwise returns `best`.
  Match longest(std::size_t position, std::size_t candidate, Match best) const {
    const std::size_t left = data_.size() - position;
    const std::size_t nice = std::min(effort_.nice, left);
    int tries = best.length >= effort_.good ? effort_.tries / 4 : effort_.tries;
    for (; isInReach(candidate, position) && tries > 0; --tries, candidate = previous_[candidate]) {
      std::size_t length = 0;
      while (length < std::min(kMaxMatch, left) && data_[candidate + length] == data_[position + length]) ++length;
      if (length <= best.length) continue;
      best = {length, candidate};
      if (length >= nice) break;
    }
    return best;
  }

 private:
  static constexpr std::size_t kHashes = std::size_t{1} << 15;
  static constexpr std::size_t kMaxDistance = 32768 - 262;

  ByteView data_;
  const Effort& effort_;
  std::vector<std::uint32_t> latest_;    // by hash
  std::vector<std::uint32_t> previous_;  // by position: the one before it with the same hash
};

Token literal(std::uint8_t byte) { return {0, byte}; }
Token repeat(std::size_t distance, std::size_t length) {
  return {static_cast<std::uint16_t>(distance), static_cast<std::uint16_t>(length)};
}

/// Takes every match right away.
std::vector<Token> findTokensGreedily(ByteView data, const Effort& effort) {
  MatchFinder finder(data, effort);
  std::vector<Token> tokens;
  for (std::size_t position = 0; position < data.size();) {
    const std::size_t candidate = finder.insert(position);
    const auto match = finder.longest(position, candidate, {kMinMatch - 1, 0});
    if (match.length < kMinMatch) {
      tokens.push_back(literal(data[position++]));
      continue;
    }
    tokens.push_back(repeat(position - match.start, match.length));
    const std::size_t end = position + match.length;
    if (match.length <= effort.lazyLimit && data.size() - end >= kMinMatch) {
      for (std::size_t i = position + 1; i < end; ++i) finder.insert(i);
    }
    position = end;
  }
  return tokens;
}

/// Before taking a match, sees whether there is a longer one starting at the next byte.
std::vector<Token> findTokensLazily(ByteView data, const Effort& effort) {
  constexpr std::size_t kTooFar = 4096;  // for a match of only three bytes
  constexpr MatchFinder::Match kNone = {kMinMatch - 1, 0};
  MatchFinder finder(data, effort);
  std::vector<Token> tokens;
  auto last = kNone;             // the match at the previous byte
  bool isLastPending = false;    // whether that byte still has to be taken care of
  std::size_t position = 0;
  while (position < data.size()) {
    const std::size_t candidate = finder.insert(position);
    auto match = kNone;
    if (last.length < effort.lazyLimit && MatchFinder::isInReach(candidate, position)) {
      match = finder.longest(position, candidate, last);
      if (match.length == kMinMatch && position - match.start > kTooFar) match = kNone;
    }
    if (last.length >= kMinMatch && match.length <= last.length) {
      tokens.push_back(repeat(position - 1 - last.start, last.length));
      const std::size_t end = position - 1 + last.length;
      while (++position < end) finder.insert(position);
      last = kNone;
      isLastPending = false;
      continue;
    }
    if (isLastPending) tokens.push_back(literal(data[position - 1]));
    isLastPending = true;
    last = match;
    ++position;
  }
  if (isLastPending) tokens.push_back(literal(data[position - 1]));
  return tokens;
}

using Counts = std::vector<std::uint32_t>;

// Builds a Huffman code. Where symbols occur equally often there are several codes that are
// equally good; the order of the steps decides which one we get.
class CodeBuilder {
 public:
  CodeBuilder(Counts counts, int maxLength) : counts_(std::move(counts)), symbols_(counts_.size()), depths_(symbols_) {
    std::vector<std::uint32_t>& heap = heap_;
    for (std::uint32_t i = 0; i < symbols_; ++i) {
      if (counts_[i] > 0) heap.push_back(i);
    }
    // There must be at least two codes. The library adds the next symbol or the first one.
    while (heap.size() < 3) {
      const std::uint32_t highest = heap.back();
      const std::uint32_t added = heap.size() == 1 ? 0 : highest < 2 ? highest + 1 : 0;
      counts_[added] = 1;
      heap.push_back(added);
    }
    for (std::size_t i = (heap.size() - 1) / 2; i > 0; --i) sink(i);

    // Keep joining the two rarest nodes. `order` lists all nodes from rare to common.
    std::vector<std::uint32_t> order;
    parents_.resize(symbols_);
    while (heap.size() > 2) {
      const std::uint32_t first = heap[1];
      heap[1] = heap.back();
      heap.pop_back();
      sink(1);
      const std::uint32_t second = heap[1];
      const auto joined = static_cast<std::uint32_t>(counts_.size());
      counts_.push_back(counts_[first] + counts_[second]);
      depths_.push_back(static_cast<std::uint8_t>(std::max(depths_[first], depths_[second]) + 1));
      parents_.push_back(0);
      parents_[first] = parents_[second] = joined;
      order.push_back(first);
      order.push_back(second);
      heap[1] = joined;
      sink(1);
    }
    findLengths(order, maxLength);
  }

  const Lengths& lengths() const { return lengths_; }

 private:
  bool isBefore(std::uint32_t a, std::uint32_t b) const {
    return counts_[a] < counts_[b] || (counts_[a] == counts_[b] && depths_[a] <= depths_[b]);
  }

  /// Moves the node at `place` down to where it belongs. Place 0 is not used.
  void sink(std::size_t place) {
    const std::uint32_t node = heap_[place];
    for (std::size_t child = place * 2; child < heap_.size(); child = place * 2) {
      if (child + 1 < heap_.size() && isBefore(heap_[child + 1], heap_[child])) ++child;
      if (isBefore(node, heap_[child])) break;
      heap_[place] = heap_[child];
      place = child;
    }
    heap_[place] = node;
  }

  void findLengths(const std::vector<std::uint32_t>& order, int maxLength) {
    lengths_.resize(symbols_);
    std::vector<int> lengths(counts_.size());  // of the nodes too
    std::array<int, kMaxCodeLength + 1> count{};
    int tooLong = 0;
    for (auto node = order.rbegin(); node != order.rend(); ++node) {
      int& length = lengths[*node];
      length = lengths[parents_[*node]] + 1;
      if (length > maxLength) {
        length = maxLength;
        ++tooLong;
      }
      if (*node < symbols_) {
        ++count[static_cast<std::size_t>(length)];
        lengths_[*node] = static_cast<std::uint8_t>(length);
      }
    }
    if (tooLong == 0) return;

    // Lengthen some of the shorter codes to make room, and then hand out the lengths again:
    // the rarest symbols get the longest codes.
    for (; tooLong > 0; tooLong -= 2) {
      auto length = static_cast<std::size_t>(maxLength - 1);
      while (count[length] == 0) --length;
      --count[length];
      count[length + 1] += 2;
      --count[static_cast<std::size_t>(maxLength)];
    }
    auto node = order.begin();
    for (int length = maxLength; length > 0; --length) {
      for (int left = count[static_cast<std::size_t>(length)]; left > 0; ++node) {
        if (*node >= symbols_) continue;
        lengths_[*node] = static_cast<std::uint8_t>(length);
        --left;
      }
    }
  }

  Counts counts_;  // of the symbols, then of the nodes that join them
  std::size_t symbols_;
  std::vector<std::uint8_t> depths_;
  std::vector<std::uint32_t> parents_;
  std::vector<std::uint32_t> heap_ = {0};
  Lengths lengths_;
};

class BitWriter {
 public:
  void bits(std::uint32_t value, int count) {
    for (int i = 0; i < count; ++i, ++used_) {
      if (used_ % 8 == 0) output_.push_back(0);
      output_.back() = static_cast<std::uint8_t>(output_.back() | (value >> i & 1u) << (used_ % 8));
    }
  }
  void skipToByte() { used_ = (used_ + 7) / 8 * 8; }
  Bytes& output() { return output_; }

 private:
  Bytes output_;
  std::size_t used_ = 0;
};

// Writes symbols, highest bit of the code first.
class SymbolWriter {
 public:
  explicit SymbolWriter(const Lengths& lengths) : lengths_(lengths), codes_(lengths.size()) {
    auto next = firstCodes(lengths);
    for (std::size_t i = 0; i < lengths.size(); ++i) {
      if (lengths[i] == 0) continue;
      std::uint32_t code = next[lengths[i]]++;
      for (int j = 0; j < lengths[i]; ++j, code >>= 1) codes_[i] = codes_[i] << 1 | (code & 1);
    }
  }
  void write(BitWriter& output, std::uint32_t symbol) const { output.bits(codes_[symbol], lengths_[symbol]); }

 private:
  Lengths lengths_;
  std::vector<std::uint32_t> codes_;
};

/// The last base that is not more than `value`.
template <std::size_t kSize>
std::uint32_t slotOf(const std::array<std::uint16_t, kSize>& bases, std::uint32_t value) {
  return static_cast<std::uint32_t>(std::upper_bound(bases.begin(), bases.end(), value) - bases.begin()) - 1;
}

struct LengthSymbol {
  std::uint32_t symbol;
  std::uint32_t extra;
};

/// Shortens the lengths of codes by noting repeats.
void shortenLengths(std::span<const std::uint8_t> lengths, std::vector<LengthSymbol>& result) {
  std::size_t i = 0;
  int last = -1;
  while (i < lengths.size()) {
    const std::uint8_t length = lengths[i];
    // After a repeat the same length may go on, as another repeat of up to 6.
    const std::size_t most = length == 0 ? 138 : length == last ? 6 : 7;
    const std::size_t least = length == 0 || length == last ? 3 : 4;
    std::size_t count = 1;
    while (count < most && i + count < lengths.size() && lengths[i + count] == length) ++count;
    i += count;
    if (count < least) {
      result.insert(result.end(), count, {length, 0});
    } else if (length != 0) {
      if (length != last) {
        result.push_back({length, 0});
        --count;
      }
      result.push_back({kRepeatLast, static_cast<std::uint32_t>(count - 3)});
    } else if (count <= 10) {
      result.push_back({kRepeatZero, static_cast<std::uint32_t>(count - 3)});
    } else {
      result.push_back({kRepeatZeroLong, static_cast<std::uint32_t>(count - 11)});
    }
    last = length;
  }
}

std::size_t usedSymbols(const Lengths& lengths) {
  std::size_t count = lengths.size();
  while (count > 0 && lengths[count - 1] == 0) --count;
  return count;
}

void writeTokens(BitWriter& output, std::span<const Token> tokens, const Lengths& literals, const Lengths& distances) {
  const SymbolWriter literalWriter(literals), distanceWriter(distances);
  for (const Token& token : tokens) {
    if (token.distance == 0) {
      literalWriter.write(output, token.value);
      continue;
    }
    const std::uint32_t length = slotOf(kLengthBase, token.value);
    literalWriter.write(output, 257 + length);
    output.bits(token.value - kLengthBase[length], kLengthExtra[length]);
    const std::uint32_t distance = slotOf(kDistanceBase, token.distance);
    distanceWriter.write(output, distance);
    output.bits(token.distance - kDistanceBase[distance], kDistanceExtra[distance]);
  }
  literalWriter.write(output, kEndOfBlock);
}

/// Writes a block in whichever way takes the least space. `content` is what it stands for.
void writeBlock(BitWriter& output, std::span<const Token> tokens, ByteView content, bool isLast) {
  Counts literalCounts(kLiterals), distanceCounts(kDistances);
  literalCounts[kEndOfBlock] = 1;
  std::size_t extraBits = 0;
  for (const Token& token : tokens) {
    if (token.distance == 0) {
      ++literalCounts[token.value];
      continue;
    }
    const std::uint32_t length = slotOf(kLengthBase, token.value);
    const std::uint32_t distance = slotOf(kDistanceBase, token.distance);
    ++literalCounts[257 + length];
    ++distanceCounts[distance];
    extraBits += kLengthExtra[length] + kDistanceExtra[distance];
  }
  const Lengths literals = CodeBuilder(literalCounts, kMaxCodeLength).lengths();
  const Lengths distances = CodeBuilder(distanceCounts, kMaxCodeLength).lengths();

  const std::size_t literalsUsed = usedSymbols(literals), distancesUsed = usedSymbols(distances);
  std::vector<LengthSymbol> shortened;
  shortenLengths(std::span(literals).first(literalsUsed), shortened);
  shortenLengths(std::span(distances).first(distancesUsed), shortened);
  Counts lengthCounts(kLengthSymbols);
  for (const LengthSymbol& length : shortened) ++lengthCounts[length.symbol];
  const Lengths ofLengths = CodeBuilder(lengthCounts, 7).lengths();
  std::size_t lengthsUsed = kLengthSymbols;
  while (lengthsUsed > 4 && ofLengths[kLengthOrder[lengthsUsed - 1]] == 0) --lengthsUsed;

  const auto bitsOf = [&](const Counts& counts, const Lengths& lengths) {
    return std::inner_product(counts.begin(), counts.end(), lengths.begin(), std::size_t{0});
  };
  std::size_t dynamicBits = extraBits + bitsOf(literalCounts, literals) + bitsOf(distanceCounts, distances) +
                            bitsOf(lengthCounts, ofLengths) + 3 * lengthsUsed + 5 + 5 + 4;
  for (const LengthSymbol& length : shortened) {
    if (length.symbol >= kRepeatLast) dynamicBits += kRepeatExtra[length.symbol - 16];
  }
  const std::size_t fixedBits =
      extraBits + bitsOf(literalCounts, fixedLiterals()) + bitsOf(distanceCounts, fixedDistances());
  const std::size_t dynamicBytes = (dynamicBits + 3 + 7) / 8, fixedBytes = (fixedBits + 3 + 7) / 8;

  output.bits(isLast, 1);
  if (content.size() + 4 <= std::min(dynamicBytes, fixedBytes)) {
    output.bits(kStored, 2);
    output.skipToByte();
    const auto size = static_cast<std::uint32_t>(content.size());
    output.bits(size, 16);
    output.bits(~size, 16);
    for (const std::uint8_t byte : content) output.bits(byte, 8);
  } else if (fixedBytes <= dynamicBytes) {
    output.bits(kFixed, 2);
    writeTokens(output, tokens, fixedLiterals(), fixedDistances());
  } else {
    output.bits(kDynamic, 2);
    output.bits(static_cast<std::uint32_t>(literalsUsed - 257), 5);
    output.bits(static_cast<std::uint32_t>(distancesUsed - 1), 5);
    output.bits(static_cast<std::uint32_t>(lengthsUsed - 4), 4);
    for (std::size_t i = 0; i < lengthsUsed; ++i) output.bits(ofLengths[kLengthOrder[i]], 3);
    const SymbolWriter writer(ofLengths);
    for (const LengthSymbol& length : shortened) {
      writer.write(output, length.symbol);
      if (length.symbol >= kRepeatLast) output.bits(length.extra, kRepeatExtra[length.symbol - 16]);
    }
    writeTokens(output, tokens, literals, distances);
  }
}

// The wrapper: two bytes that give the level among other things, and a checksum at the end.
constexpr std::uint8_t kWrapper = 0x78;
constexpr std::uint8_t kLowEffortMark = 0x01;
constexpr std::uint8_t kUsualEffortMark = 0x9C;

}  // namespace

Bytes deflate(ByteView content, int level) {
  constexpr std::size_t kBlockTokens = 16383;
  const std::vector<Token> tokens =
      level == 1 ? findTokensGreedily(content, kLowEffort) : findTokensLazily(content, kUsualEffort);

  BitWriter output;
  output.bits(kWrapper, 8);
  output.bits(level == 1 ? kLowEffortMark : kUsualEffortMark, 8);
  std::size_t start = 0, position = 0;
  do {
    const auto block = std::span(tokens).subspan(start, std::min(kBlockTokens, tokens.size() - start));
    std::size_t size = 0;
    for (const Token& token : block) size += token.distance == 0 ? 1 : token.value;
    // A full block ends right away, so there may be an empty one after it.
    start += block.size();
    writeBlock(output, block, content.subspan(position, size), block.size() < kBlockTokens);
    position += size;
    if (block.size() < kBlockTokens) break;
  } while (true);
  output.skipToByte();
  const std::uint32_t sum = checksum(content);
  for (int shift = 24; shift >= 0; shift -= 8) output.bits(sum >> shift & 0xFF, 8);
  return std::move(output.output());
}

std::optional<DeflateStream> inflate(ByteView input) {
  if (input.size() < 2 || input[0] != kWrapper) return std::nullopt;
  if (input[1] != kLowEffortMark && input[1] != kUsualEffortMark) return std::nullopt;
  DeflateStream stream;
  stream.level = input[1] == kLowEffortMark ? 1 : 6;
  BitReader reader(input.subspan(2));
  try {
    stream.content = readBlocks(reader);
  } catch (const EndOfInput&) {
    return std::nullopt;
  }
  const Bytes packed = deflate(stream.content, stream.level);
  if (packed.size() > input.size() || !std::equal(packed.begin(), packed.end(), input.begin())) return std::nullopt;
  stream.size = packed.size();
  return stream;
}

}  // namespace silpack::samba
