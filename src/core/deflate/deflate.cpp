#include "core/deflate/deflate.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <numeric>
#include <span>
#include <utility>

namespace silpack::rfc1951 {
namespace {

constexpr std::size_t kMinMatch = 3;
constexpr std::size_t kMaxMatch = 258;
constexpr std::size_t kEndOfBlock = 256;

constexpr std::size_t kLiteralCodes = 286;
constexpr std::size_t kDistanceCodes = 30;
constexpr std::size_t kCodeLengthAlphabetSize = 19;

enum BlockType : unsigned { kStored = 0, kFixed = 1, kDynamic = 2 };

// Codes for lengths and distances stand for ranges: a first value, and some extra bits.
struct Range {
  std::uint16_t first;
  std::uint8_t extraBits;
};

constexpr auto kLengths = [] {
  std::array<Range, 29> ranges{};
  std::size_t first = kMinMatch;
  for (std::size_t i = 0; i < 28; ++i) {
    const std::size_t extra = i < 8 ? 0 : i / 4 - 1;
    ranges[i] = {static_cast<std::uint16_t>(first), static_cast<std::uint8_t>(extra)};
    first += std::size_t{1} << extra;
  }
  ranges[28] = {kMaxMatch, 0};
  return ranges;
}();

constexpr auto kDistances = [] {
  std::array<Range, kDistanceCodes> ranges{};
  std::size_t first = 1;
  for (std::size_t i = 0; i < kDistanceCodes; ++i) {
    const std::size_t extra = i < 4 ? 0 : i / 2 - 1;
    ranges[i] = {static_cast<std::uint16_t>(first), static_cast<std::uint8_t>(extra)};
    first += std::size_t{1} << extra;
  }
  return ranges;
}();

/// The code whose range `value` is in.
template <std::size_t count>
std::size_t codeOf(const std::array<Range, count>& ranges, std::size_t value) {
  const auto above = std::upper_bound(ranges.begin(), ranges.end(), value,
                                      [](std::size_t v, const Range& range) { return v < range.first; });
  return static_cast<std::size_t>(above - ranges.begin()) - 1;
}

// The code lengths of a dynamic block are written with a code of their own. These have a
// special meaning in it.
constexpr std::uint8_t kRepeatPrevious = 16;  // 3 to 6 times, 2 extra bits
constexpr std::uint8_t kRepeatZero = 17;      // 3 to 10 times, 3 extra bits
constexpr std::uint8_t kRepeatZeroLong = 18;  // 11 to 138 times, 7 extra bits
constexpr std::array<std::uint8_t, kCodeLengthAlphabetSize> kCodeLengthOrder = {
    16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};

std::size_t codeLengthExtraBits(std::size_t code) {
  return code == kRepeatPrevious ? 2 : code == kRepeatZero ? 3 : code == kRepeatZeroLong ? 7 : 0;
}

/// The code lengths of a block that uses the fixed code.
std::array<std::uint8_t, 288> fixedLengths() {
  std::array<std::uint8_t, 288> lengths{};
  std::fill(lengths.begin(), lengths.end(), std::uint8_t{8});
  std::fill(lengths.begin() + 144, lengths.begin() + 256, std::uint8_t{9});
  std::fill(lengths.begin() + 256, lengths.begin() + 280, std::uint8_t{7});
  return lengths;
}
constexpr std::array<std::uint8_t, kDistanceCodes> kFixedDistanceLengths = [] {
  std::array<std::uint8_t, kDistanceCodes> lengths{};
  lengths.fill(5);
  return lengths;
}();

/// Codes are assigned in order of length, then of symbol. They are written highest bit first,
/// while everything else is written lowest bit first, so they are stored reversed.
std::vector<std::uint16_t> assignCanonicalHuffmanCodes(std::span<const std::uint8_t> lengths) {
  std::array<std::size_t, 16> withLength{};
  for (const std::uint8_t length : lengths) ++withLength[length];
  std::array<std::size_t, 16> next{};
  for (std::size_t length = 2; length < next.size(); ++length)
    next[length] = (next[length - 1] + withLength[length - 1]) << 1;
  std::vector<std::uint16_t> codes(lengths.size());
  for (std::size_t i = 0; i < lengths.size(); ++i) {
    if (lengths[i] == 0) continue;
    auto code = static_cast<std::uint32_t>(next[lengths[i]]++);
    for (int bit = 0; bit < lengths[i]; ++bit, code >>= 1)
      codes[i] = static_cast<std::uint16_t>(codes[i] * 2u + (code & 1u));
  }
  return codes;
}

class BitReader {
 public:
  explicit BitReader(ByteView input) : input_(input) {}

  std::size_t read(std::size_t count) {
    std::size_t value = 0;
    for (std::size_t i = 0; i < count; ++i) value |= readBit() << i;
    return value;
  }
  std::size_t readBit() {
    if (position_ >= input_.size() * 8) {
      failed_ = true;
      return 0;
    }
    const std::size_t bit = input_[position_ / 8] >> (position_ % 8) & 1u;
    ++position_;
    return bit;
  }
  void skipToByte() { position_ = (position_ + 7) / 8 * 8; }

  bool failed() const { return failed_; }
  bool atEnd() const { return (position_ + 7) / 8 == input_.size(); }

 private:
  ByteView input_;
  std::size_t position_ = 0;  // in bits
  bool failed_ = false;
};

/// Decodes one symbol at a time, bit by bit.
class HuffmanDecoder {
 public:
  explicit HuffmanDecoder(std::span<const std::uint8_t> lengths) {
    for (const std::uint8_t length : lengths) ++counts_[length];
    counts_[0] = 0;
    for (std::size_t length = 1; length < counts_.size(); ++length) {
      for (std::size_t i = 0; i < lengths.size(); ++i) {
        if (lengths[i] == length) symbols_.push_back(static_cast<std::uint16_t>(i));
      }
    }
  }

  /// Returns an impossible symbol if the bits are not a code.
  std::size_t read(BitReader& bits) const {
    std::size_t code = 0, first = 0, index = 0;
    for (std::size_t length = 1; length < counts_.size(); ++length) {
      code = code << 1 | bits.readBit();
      first <<= 1;
      if (code < first + counts_[length]) return symbols_[index + code - first];
      first += counts_[length];
      index += counts_[length];
    }
    return ~std::size_t{0};
  }

 private:
  std::array<std::size_t, 16> counts_{};
  std::vector<std::uint16_t> symbols_;
};

bool readCodeLengths(BitReader& bits, std::vector<std::uint8_t>& literals,
                     std::vector<std::uint8_t>& distances) {
  const std::size_t literalCount = bits.read(5) + 257;
  const std::size_t distanceCount = bits.read(5) + 1;
  const std::size_t headerCodeCount = bits.read(4) + 4;
  std::array<std::uint8_t, kCodeLengthAlphabetSize> headerCodeLengths{};
  for (std::size_t i = 0; i < headerCodeCount; ++i)
    headerCodeLengths[kCodeLengthOrder[i]] = static_cast<std::uint8_t>(bits.read(3));
  const HuffmanDecoder reader(headerCodeLengths);

  std::vector<std::uint8_t> lengths;
  while (lengths.size() < literalCount + distanceCount) {
    const std::size_t code = reader.read(bits);
    if (code >= kCodeLengthAlphabetSize || bits.failed()) return false;
    if (code < kRepeatPrevious) {
      lengths.push_back(static_cast<std::uint8_t>(code));
      continue;
    }
    if (code == kRepeatPrevious && lengths.empty()) return false;
    const std::uint8_t value = code == kRepeatPrevious ? lengths.back() : std::uint8_t{0};
    const std::size_t least = code == kRepeatZeroLong ? 11 : 3;
    lengths.insert(lengths.end(), least + bits.read(codeLengthExtraBits(code)), value);
  }
  if (lengths.size() != literalCount + distanceCount) return false;
  const auto middle = lengths.begin() + static_cast<std::ptrdiff_t>(literalCount);
  literals.assign(lengths.begin(), middle);
  distances.assign(middle, lengths.end());
  return true;
}

/// Reads a block with compressed contents, after its header. Returns the number of literals
/// and matches in it.
std::optional<std::size_t> readBlock(BitReader& bits, const HuffmanDecoder& literals,
                                     const HuffmanDecoder& distances, Bytes& output) {
  for (std::size_t count = 0;; ++count) {
    const std::size_t symbol = literals.read(bits);
    if (symbol == kEndOfBlock) return count;
    if (symbol >= kLiteralCodes || bits.failed()) return std::nullopt;
    if (symbol < kEndOfBlock) {
      output.push_back(static_cast<std::uint8_t>(symbol));
      continue;
    }
    const Range lengths = kLengths[symbol - kEndOfBlock - 1];
    const std::size_t length = lengths.first + bits.read(lengths.extraBits);
    const std::size_t distanceCode = distances.read(bits);
    if (distanceCode >= kDistanceCodes) return std::nullopt;
    const std::size_t distance =
        kDistances[distanceCode].first + bits.read(kDistances[distanceCode].extraBits);
    if (distance > output.size() || bits.failed()) return std::nullopt;
    for (std::size_t i = 0; i < length; ++i) output.push_back(output[output.size() - distance]);
  }
}

// A caller recording token counts needs every block to be compressed.
// Otherwise we can read stored bytes and stop before any following data.
std::optional<Bytes> decode(ByteView input, std::vector<std::size_t>* blockLengths) {
  BitReader bits(input);
  Bytes contents;
  bool last = false;
  while (!last) {
    last = bits.read(1) == 1;
    const std::size_t type = bits.read(2);
    if (type == kStored && !blockLengths) {
      bits.skipToByte();
      const std::size_t size = bits.read(16);
      if ((bits.read(16) ^ size) != 0xFFFF || bits.failed()) return std::nullopt;
      for (std::size_t i = 0; i < size; ++i) contents.push_back(static_cast<std::uint8_t>(bits.read(8)));
      if (bits.failed()) return std::nullopt;
      continue;
    }
    std::optional<std::size_t> length;
    if (type == kFixed) {
      length =
          readBlock(bits, HuffmanDecoder(fixedLengths()), HuffmanDecoder(kFixedDistanceLengths), contents);
    } else if (type == kDynamic) {
      std::vector<std::uint8_t> literals, distances;
      if (!readCodeLengths(bits, literals, distances)) return std::nullopt;
      length = readBlock(bits, HuffmanDecoder(literals), HuffmanDecoder(distances), contents);
    }
    if (!length || bits.failed()) return std::nullopt;
    if (blockLengths) blockLengths->push_back(*length);
  }
  if (blockLengths && !bits.atEnd()) return std::nullopt;
  return contents;
}

struct Token {
  std::uint16_t distance = 0;  // 0 for a literal
  std::uint16_t value = 0;     // the literal, or the length of the match
};

// Find repeats in a chain of positions with the same three-byte hash,
// searching the most recent position first.
class HashChainMatchFinder {
 public:
  // The two encoders differ at the edge of the search window.
  enum class Window { kAbsolute, kSliding };
  HashChainMatchFinder(ByteView data, Window window) : data_(data), window_(window), previous_(data.size()) {}

  // Level 1 takes a match immediately and skips the insides of long matches.
  std::vector<Token> greedy() {
    std::vector<Token> result;
    for (std::size_t position = 0; position < data_.size();) {
      const auto candidate = insert(position);
      if (candidate != kNone) {
        const auto match = longestMatch(position, candidate, kMinMatch - 1, kFast);
        if (match.length >= kMinMatch) {
          result.push_back(
              {static_cast<std::uint16_t>(position - match.start), static_cast<std::uint16_t>(match.length)});
          const auto end = position + match.length;
          if (match.length <= 4 && data_.size() - end >= kMinMatch) {
            for (std::size_t i = position + 1; i < end; ++i) insert(i);
          }
          position = end;
          continue;
        }
      }
      result.push_back({0, data_[position++]});
    }
    return result;
  }

  // Level 6 prefers a longer match starting at the next position.
  std::vector<Token> lazy(bool filtered) {
    std::vector<Token> result;
    Lz77Match previous;
    bool pending = false;  // the byte before `position` has not been coded
    std::size_t position = 0;
    while (position < data_.size()) {
      if (window_ == Window::kSliding) moveWindow(position);
      const std::size_t candidate = insert(position);
      Lz77Match match;
      if (candidate != kNone && previous.length < kMaxLazy) {
        match = longestMatch(position, candidate, previous.length, kDefault);
        if ((filtered && match.length <= 5) ||
            (match.length == kMinMatch && position - match.start > kTooFarForShortMatch))
          match = {};
      }
      if (previous.length >= kMinMatch && match.length <= previous.length) {
        const std::size_t end = position - 1 + previous.length;
        result.push_back({static_cast<std::uint16_t>(position - 1 - previous.start),
                          static_cast<std::uint16_t>(previous.length)});
        for (++position; position < end; ++position) insert(position);
        previous = {};
        pending = false;
        continue;
      }
      if (pending) result.push_back({0, data_[position - 1]});
      pending = true;
      previous = match;
      ++position;
    }
    if (pending) result.push_back({0, data_.back()});
    return result;
  }

 private:
  struct Effort {
    std::size_t tries;  // number of candidates to check
    std::size_t nice;   // stop after a match of this length
  };
  static constexpr Effort kFast{4, 8}, kDefault{128, 128};
  static constexpr std::size_t kMaxLazy = 16;
  static constexpr std::size_t kGoodLength = 8;
  static constexpr std::size_t kTooFarForShortMatch = 4096;

  static constexpr std::size_t kWindow = 32768;
  static constexpr std::size_t kLookahead = kMaxMatch + kMinMatch + 1;
  static constexpr std::size_t kMaxDistance = kWindow - kLookahead;
  static constexpr std::size_t kNone = ~std::size_t{0};

  struct Lz77Match {
    std::size_t start = 0;
    std::size_t length = kMinMatch - 1;
  };

  /// Adds the position to the chain of places with the same three bytes, and returns the
  /// one before it.
  std::size_t insert(std::size_t position) {
    if (position + kMinMatch > data_.size()) return kNone;
    const std::uint32_t mixed = std::uint32_t{data_[position]} << 10 ^
                                std::uint32_t{data_[position + 1]} << 5 ^ std::uint32_t{data_[position + 2]};
    const std::size_t hash = mixed & (heads_.size() - 1);
    const std::size_t head = heads_[hash];
    previous_[position] = head;
    heads_[hash] = position;
    return usable(head) && position - head <= kMaxDistance ? head : kNone;
  }

  // The compressor keeps the data in a buffer of two windows, and moves it down by one when it
  // gets to the end. It cannot tell the first position in the buffer from no position.
  bool usable(std::size_t position) const { return position != kNone && position > bufferStart_; }
  void moveWindow(std::size_t position) {
    if (position - bufferStart_ >= kWindow + kMaxDistance) bufferStart_ += kWindow;
  }

  Lz77Match longestMatch(std::size_t position, std::size_t candidate, std::size_t lengthToBeat,
                         Effort effort) const {
    const std::size_t longest = std::min(kMaxMatch, data_.size() - position);
    const std::size_t nice = std::min(effort.nice, longest);
    Lz77Match best{.start = 0, .length = lengthToBeat};
    std::size_t tries = lengthToBeat >= kGoodLength ? effort.tries / 4 : effort.tries;
    // In a sliding buffer only the first candidate can be exactly
    // kMaxDistance away. The absolute search includes that distance throughout.
    const std::size_t limit = kMaxDistance - (window_ == Window::kSliding ? 1u : 0u);
    do {
      std::size_t length = 0;
      while (length < longest && data_[candidate + length] == data_[position + length]) ++length;
      if (length > best.length) {
        best = {candidate, length};
        if (length >= nice) break;
      }
      candidate = previous_[candidate];
    } while (--tries > 0 && usable(candidate) && position - candidate <= limit);
    return best;
  }

  ByteView data_;
  Window window_;
  std::vector<std::size_t> heads_ = std::vector<std::size_t>(std::size_t{1} << 15, kNone);
  std::vector<std::size_t> previous_;
  std::size_t bufferStart_ = 0;
};

class BitWriter {
 public:
  void write(std::size_t value, std::size_t count) {
    for (std::size_t i = 0; i < count; ++i) {
      if (used_ % 8 == 0) output_.push_back(0);
      output_.back() = static_cast<std::uint8_t>(output_.back() | (value >> i & 1) << (used_ % 8));
      ++used_;
    }
  }
  void skipToByte() { used_ = (used_ + 7) / 8 * 8; }
  Bytes take() { return std::move(output_); }

 private:
  Bytes output_;
  std::size_t used_ = 0;  // in bits
};

// The lengths of a Huffman code for symbols that occur `counts` times. Which of the many
// optimal codes comes out depends on the order in which equal counts are joined, so the order
// follows the usual compressor: its heap prefers the smaller count, then the shallower
// tree, and is otherwise settled by how the heap moves its items.
class HuffmanLengths {
 public:
  HuffmanLengths(std::span<const std::size_t> counts, std::size_t maxLength)
      : counts_(counts.begin(), counts.end()), depth_(counts.size()), maxLength_(maxLength) {
    const std::size_t symbols = counts.size();
    for (std::size_t i = 0; i < symbols; ++i) {
      if (counts_[i] > 0) heap_.push_back(i);
    }
    // There are always at least two codes. The missing ones go to symbols near the start.
    while (heap_.size() < 2) {
      const std::size_t last = heap_.empty() ? ~std::size_t{0} : heap_.back();
      const std::size_t extra = heap_.empty() || last < 2 ? last + 1 : 0;
      counts_[extra] = 1;
      heap_.push_back(extra);
    }
    std::vector<std::size_t> parents(symbols);
    for (std::size_t i = heap_.size() / 2; i-- > 0;) siftDown(i);

    std::vector<std::size_t> joined;  // in the order in which they left the heap
    while (heap_.size() > 1) {
      const std::size_t a = heap_[0];
      heap_[0] = heap_.back();
      heap_.pop_back();
      siftDown(0);
      const std::size_t b = heap_[0];
      const std::size_t parent = counts_.size();
      counts_.push_back(counts_[a] + counts_[b]);
      depth_.push_back(std::max(depth_[a], depth_[b]) + 1);
      parents.push_back(0);
      parents[a] = parents[b] = parent;
      joined.push_back(a);
      joined.push_back(b);
      heap_[0] = parent;
      siftDown(0);
    }
    joined.push_back(heap_[0]);

    // From the root down. Whatever gets too deep stays at the maximum for now.
    lengths_.resize(counts_.size());
    std::vector<std::size_t> withLength(maxLength_ + 1);
    std::size_t tooLong = 0;
    for (std::size_t i = joined.size() - 1; i-- > 0;) {
      const std::size_t node = joined[i];
      std::size_t length = lengths_[parents[node]] + 1u;
      if (length > maxLength_) {
        length = maxLength_;
        ++tooLong;
      }
      lengths_[node] = static_cast<std::uint8_t>(length);
      if (node < symbols) ++withLength[length];
    }
    if (tooLong > 0) shorten(joined, symbols, withLength, tooLong);
    lengths_.resize(symbols);
  }

  std::vector<std::uint8_t> take() { return std::move(lengths_); }

 private:
  bool before(std::size_t a, std::size_t b) const {
    return counts_[a] < counts_[b] || (counts_[a] == counts_[b] && depth_[a] <= depth_[b]);
  }

  void siftDown(std::size_t place) {
    const std::size_t item = heap_[place];
    for (std::size_t child = 2 * place + 1; child < heap_.size(); child = 2 * place + 1) {
      if (child + 1 < heap_.size() && before(heap_[child + 1], heap_[child])) ++child;
      if (before(item, heap_[child])) break;
      heap_[place] = heap_[child];
      place = child;
    }
    heap_[place] = item;
  }

  /// Makes room for the codes that were cut off, by moving others down, and then hands out
  /// the lengths again: the longest ones to the rarest symbols.
  void shorten(const std::vector<std::size_t>& joined, std::size_t symbols,
               std::vector<std::size_t>& withLength, std::size_t tooLong) {
    for (std::ptrdiff_t left = static_cast<std::ptrdiff_t>(tooLong); left > 0; left -= 2) {
      std::size_t length = maxLength_ - 1;
      while (withLength[length] == 0) --length;
      --withLength[length];
      withLength[length + 1] += 2;
      --withLength[maxLength_];
    }
    std::size_t next = 0;
    for (std::size_t length = maxLength_; length > 0; --length) {
      for (std::size_t n = withLength[length]; n > 0; ++next) {
        if (joined[next] >= symbols) continue;
        lengths_[joined[next]] = static_cast<std::uint8_t>(length);
        --n;
      }
    }
  }

  std::vector<std::size_t> counts_;  // of the symbols, then of the joined trees
  std::vector<std::size_t> depth_;
  std::size_t maxLength_;
  std::vector<std::size_t> heap_;
  std::vector<std::uint8_t> lengths_;
};

struct CodeLengthSymbol {
  std::uint8_t code;
  std::uint8_t extra;
};

/// Writes a list of code lengths as symbols of the code for code lengths.
void encodeCodeLengthRuns(std::span<const std::uint8_t> lengths, std::vector<CodeLengthSymbol>& output) {
  for (std::size_t i = 0; i < lengths.size();) {
    const std::uint8_t value = lengths[i];
    std::size_t run = 1;
    while (i + run < lengths.size() && lengths[i + run] == value) ++run;
    i += run;
    if (value != 0) {
      output.push_back({value, 0});
      --run;
    }
    const std::size_t most = value == 0 ? 138 : 6;
    while (run >= 3) {
      const std::size_t n = std::min(run, most);
      if (value != 0)
        output.push_back({kRepeatPrevious, static_cast<std::uint8_t>(n - 3)});
      else if (n <= 10)
        output.push_back({kRepeatZero, static_cast<std::uint8_t>(n - 3)});
      else
        output.push_back({kRepeatZeroLong, static_cast<std::uint8_t>(n - 11)});
      run -= n;
    }
    for (; run > 0; --run) output.push_back({value, 0});
  }
}

void writeTokens(std::span<const Token> tokens, std::span<const std::uint8_t> literalLengths,
                 std::span<const std::uint8_t> distanceLengths, BitWriter& bits) {
  const auto literalCodes = assignCanonicalHuffmanCodes(literalLengths);
  const auto distanceCodes = assignCanonicalHuffmanCodes(distanceLengths);
  for (const Token token : tokens) {
    if (token.distance == 0) {
      bits.write(literalCodes[token.value], literalLengths[token.value]);
      continue;
    }
    const std::size_t length = codeOf(kLengths, token.value);
    const std::size_t distance = codeOf(kDistances, token.distance);
    bits.write(literalCodes[kEndOfBlock + 1 + length], literalLengths[kEndOfBlock + 1 + length]);
    bits.write(token.value - std::size_t{kLengths[length].first}, kLengths[length].extraBits);
    bits.write(distanceCodes[distance], distanceLengths[distance]);
    bits.write(token.distance - std::size_t{kDistances[distance].first}, kDistances[distance].extraBits);
  }
  bits.write(literalCodes[kEndOfBlock], literalLengths[kEndOfBlock]);
}

/// The size of the codes in bits.
std::size_t bitCount(std::span<const std::size_t> counts, std::span<const std::uint8_t> lengths) {
  return std::inner_product(counts.begin(), counts.end(), lengths.begin(), std::size_t{0});
}

void writeBlock(std::span<const Token> tokens, bool last, BitWriter& bits,
                std::optional<ByteView> original = std::nullopt) {
  std::vector<std::size_t> literalCounts(kLiteralCodes), distanceCounts(kDistanceCodes),
      headerSymbolCounts(kCodeLengthAlphabetSize);
  literalCounts[kEndOfBlock] = 1;
  std::size_t extraBits = 0;  // of lengths and distances
  for (const Token token : tokens) {
    if (token.distance == 0) {
      ++literalCounts[token.value];
      continue;
    }
    const std::size_t length = codeOf(kLengths, token.value);
    const std::size_t distance = codeOf(kDistances, token.distance);
    ++literalCounts[kEndOfBlock + 1 + length];
    ++distanceCounts[distance];
    extraBits += kLengths[length].extraBits + std::size_t{kDistances[distance].extraBits};
  }
  auto literalLengths = HuffmanLengths(literalCounts, 15).take();
  auto distanceLengths = HuffmanLengths(distanceCounts, 15).take();
  const auto withoutTrailingZeros = [](std::vector<std::uint8_t>& lengths) {
    while (lengths.back() == 0) lengths.pop_back();
  };
  withoutTrailingZeros(literalLengths);
  withoutTrailingZeros(distanceLengths);
  const std::size_t literalsUsed = literalLengths.size();
  const std::size_t distancesUsed = distanceLengths.size();

  std::vector<CodeLengthSymbol> header;
  encodeCodeLengthRuns(literalLengths, header);
  encodeCodeLengthRuns(distanceLengths, header);
  for (const CodeLengthSymbol& code : header) ++headerSymbolCounts[code.code];
  const auto headerCodeLengths = HuffmanLengths(headerSymbolCounts, 7).take();
  std::size_t used = kCodeLengthAlphabetSize;
  while (used > 4 && headerCodeLengths[kCodeLengthOrder[used - 1]] == 0) --used;

  std::size_t headerBits = 5 + 5 + 4 + 3 * used;
  for (const CodeLengthSymbol& code : header)
    headerBits += headerCodeLengths[code.code] + codeLengthExtraBits(code.code);
  literalLengths.resize(kLiteralCodes);
  distanceLengths.resize(kDistanceCodes);
  const std::size_t dynamicBits = headerBits + bitCount(literalCounts, literalLengths) +
                                  bitCount(distanceCounts, distanceLengths) + extraBits;
  const auto fixed = fixedLengths();
  const std::size_t fixedBits =
      bitCount(literalCounts, fixed) + bitCount(distanceCounts, kFixedDistanceLengths) + extraBits;

  bits.write(last ? 1 : 0, 1);
  // The sizes are compared in whole bytes.
  const auto fixedBytes = (fixedBits + 3 + 7) / 8;
  const auto dynamicBytes = (dynamicBits + 3 + 7) / 8;
  if (original && original->size() + 4 <= std::min(dynamicBytes, fixedBytes)) {
    bits.write(kStored, 2);
    bits.skipToByte();
    bits.write(original->size(), 16);
    bits.write(~original->size(), 16);
    for (const auto byte : *original) bits.write(byte, 8);
    return;
  }
  if (fixedBytes <= dynamicBytes) {
    bits.write(kFixed, 2);
    writeTokens(tokens, fixed, kFixedDistanceLengths, bits);
    return;
  }
  bits.write(kDynamic, 2);
  bits.write(literalsUsed - 257, 5);
  bits.write(distancesUsed - 1, 5);
  bits.write(used - 4, 4);
  for (std::size_t i = 0; i < used; ++i) bits.write(headerCodeLengths[kCodeLengthOrder[i]], 3);
  const auto headerCodes = assignCanonicalHuffmanCodes(headerCodeLengths);
  for (const CodeLengthSymbol& code : header) {
    bits.write(headerCodes[code.code], headerCodeLengths[code.code]);
    bits.write(code.extra, codeLengthExtraBits(code.code));
  }
  writeTokens(tokens, literalLengths, distanceLengths, bits);
}

}  // namespace

std::optional<Inflated> decodeBlocks(ByteView input) {
  std::vector<std::size_t> blocks;
  auto contents = decode(input, &blocks);
  if (!contents) return std::nullopt;
  return Inflated{std::move(*contents), std::move(blocks)};
}

std::optional<Bytes> decodePrefix(ByteView input) { return decode(input, nullptr); }

Bytes encodeBlocks(const Inflated& inflated, bool filtered) {
  const std::vector<Token> tokens =
      HashChainMatchFinder(inflated.contents, HashChainMatchFinder::Window::kSliding).lazy(filtered);
  BitWriter bits;
  std::size_t position = 0;
  for (std::size_t i = 0; i < inflated.blockLengths.size(); ++i) {
    const std::size_t length = std::min(inflated.blockLengths[i], tokens.size() - position);
    writeBlock(std::span(tokens).subspan(position, length), i + 1 == inflated.blockLengths.size(), bits);
    position += length;
  }
  return bits.take();
}

Bytes encodeStream(ByteView content, int level) {
  constexpr std::size_t kBlockTokens = 16383;
  HashChainMatchFinder finder(content, HashChainMatchFinder::Window::kAbsolute);
  const auto tokens = level == 1 ? finder.greedy() : finder.lazy(false);
  BitWriter bits;
  std::size_t position = 0;
  std::span<const Token> rest(tokens);
  // A full block ends immediately, so there may be an empty one after it.
  for (;;) {
    const auto block = rest.first(std::min(rest.size(), kBlockTokens));
    std::size_t size = 0;
    for (const Token& token : block) size += token.distance == 0 ? 1 : token.value;
    const bool last = block.size() < kBlockTokens;
    writeBlock(block, last, bits, content.subspan(position, size));
    if (last) return bits.take();
    position += size;
    rest = rest.subspan(block.size());
  }
}

}  // namespace silpack::rfc1951
