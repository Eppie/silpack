#include "files/osdb/test_table.h"

#include <algorithm>
#include <bit>
#include <chrono>
#include <numeric>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace silpack::osdb {
namespace {

enum Column : std::size_t { kKey, kInt, kSigned, kFloat, kDouble, kDate, kCode, kName, kAddress };

constexpr std::size_t kCodeLength = 10;
constexpr std::size_t kNameLength = 20;
constexpr std::int64_t kBillion = 1'000'000'000;

// The two bytes in front of each row. Zeros are left out and marked by a bit.
constexpr std::uint8_t kFlags = 0x60;
constexpr std::uint8_t kKeyIsZero = 1;
constexpr std::uint8_t kIntIsZero = 2;
constexpr std::uint8_t kAddressIsShort = 2;  // in the second byte

// A row starts with its size and fills a multiple of 4 bytes. There are two kinds of headers.
constexpr std::uint8_t kFullBlock = 1;
constexpr std::uint8_t kPaddedBlock = 3;

constexpr std::uint64_t kModulus = 2147483647;

constexpr std::uint64_t nextRandom(std::uint64_t state) { return state * 16807 % kModulus; }

/// A text of random characters. Each random number gives 30 bits, or five characters.
std::string randomText(std::uint64_t seed, std::size_t length, char lastLetter) {
  std::string text;
  while (text.size() < length) {
    seed = nextRandom(seed);
    std::uint64_t bits = (seed << 30) / kModulus;
    for (int i = 0; i < 5; ++i, bits >>= 6) {
      // The alphabet is aAbBcC...zZ0123456789: and one more.
      const auto n = static_cast<int>(bits & 63);
      text += static_cast<char>(n < 52   ? (n % 2 ? 'A' : 'a') + n / 2
                                : n < 62 ? '0' + n - 52
                                : n < 63 ? ':'
                                         : lastLetter);
    }
  }
  text.resize(length);
  return text;
}

std::string littleEndian(std::uint32_t value) {
  std::string bytes;
  for (int shift = 0; shift < 32; shift += 8) bytes += static_cast<char>(value >> shift);
  return bytes;
}

std::string numberOrNothing(std::int64_t value) {
  return value == 0 ? "" : littleEndian(static_cast<std::uint32_t>(value));
}

std::string withLength(const std::string& text) { return static_cast<char>(text.size()) + text; }

/// n * range / steps, rounded to the nearest whole number. A half is rounded up.
std::int64_t spread(std::int64_t n, std::int64_t range, std::int64_t steps) {
  return (2 * n * range + steps) / (2 * steps);
}

/// The nth of 100 evenly spaced whole numbers from -limit to limit.
std::int64_t centered(std::int64_t n, std::int64_t limit) {
  const std::int64_t size = spread(std::max(n, 99 - n), 2 * limit, 99) - limit;
  return n < 50 ? -size : size;
}

std::string asFloat(std::int64_t value) {
  return littleEndian(std::bit_cast<std::uint32_t>(static_cast<float>(value)));
}

/// Days since the start of 1900 as month/day/year.
std::string dateText(std::int64_t days) {
  const std::chrono::year_month_day date{std::chrono::sys_days{std::chrono::year{1900} / 1 / 1} +
                                         std::chrono::days{days}};
  return std::to_string(static_cast<unsigned>(date.month())) + '/' +
         std::to_string(static_cast<unsigned>(date.day())) + '/' + std::to_string(static_cast<int>(date.year()));
}

std::string fullAddress(std::size_t n) {
  return n == 0 ? std::string(kFirstAddress) : randomText(20 * n + 12, kMaxAddress, ' ');
}

// The values of one column before they were shuffled, as they are written to the file. Where there
// are only 100, each stands for 1,000 rows.
class ColumnValues {
 public:
  ColumnValues(std::size_t column, const TableParameters& parameters) {
    const bool isUnique = column == kKey || column == kInt || column == kDate || column == kCode;
    texts_.reserve(isUnique ? kRows : kTexts);
    for (std::size_t i = 0; i < (isUnique ? kRows : kTexts); ++i)
      texts_.push_back(make(column, i, parameters));
    rowsPerText_ = kRows / texts_.size();
    for (std::size_t i = 0; i < texts_.size(); ++i) numbers_.try_emplace(texts_[i], i);
  }

  const std::string& at(std::size_t rank) const { return texts_[rank / rowsPerText_]; }

  /// The same number for all ranks with the same value, or -1 if there is no such value.
  std::int64_t numberOf(std::string_view text) const {
    const auto found = numbers_.find(text);
    return found == numbers_.end() ? -1 : static_cast<std::int64_t>(found->second);
  }

 private:
  static std::string make(std::size_t column, std::size_t i, const TableParameters& parameters) {
    const auto n = static_cast<std::int64_t>(i);
    switch (column) {
      case kKey: return numberOrNothing(n == 0 ? 0 : n + 1);
      case kInt: return numberOrNothing(n == 0 ? 0 : 1 + spread(n, kBillion - 1, kRows - 1));
      case kSigned: return numberOrNothing(100 + n);
      case kFloat: return asFloat(centered(n, kBillion / 2));
      case kDouble: {  // followed by the same as a decimal number
        const std::int64_t value = centered(n, kBillion);
        return asFloat(value) + withLength(std::to_string(value) + ".00");
      }
      case kDate: return withLength(dateText(((n + 1) * 36524 - 1) / static_cast<std::int64_t>(kRows)));
      case kCode:
        if (n == 0) return "BENCHMARKS";
        return randomText(static_cast<std::uint64_t>(2 * (1 + spread(n, kBillion, kRows - 1))), kCodeLength, '.');
      case kName:
        if (n == 0) return "THE+ASAP+BENCHMARKS+";
        return randomText(static_cast<std::uint64_t>(2 * (1 + spread(n, kBillion, 99))), kNameLength, ' ');
      default: {
        const std::string text = fullAddress(i).substr(0, parameters.addressLengths[i]);
        return text.size() == kMaxAddress ? text : withLength(text);
      }
    }
  }

  std::vector<std::string> texts_;
  std::unordered_map<std::string_view, std::size_t> numbers_;
  std::size_t rowsPerText_ = 1;
};

/// The rank of the value that each row gets.
std::vector<std::uint32_t> shuffledRanks(std::uint64_t state) {
  std::vector<std::uint32_t> ranks(kRows);
  std::iota(ranks.begin(), ranks.end(), 0u);
  for (std::size_t i = kRows - 1; i > 0; --i, state = nextRandom(state)) {
    std::swap(ranks[i], ranks[state % (i + 1)]);
  }
  return ranks;
}

using Row = std::array<std::string_view, kColumns>;

/// Splits the file into rows and columns.
std::optional<std::vector<Row>> readRows(ByteView input) {
  std::vector<Row> rows;
  const std::string_view all(reinterpret_cast<const char*>(input.data()), input.size());
  std::size_t position = 0;
  while (position < all.size() && rows.size() < kRows) {
    const std::size_t header = input[position] == kPaddedBlock ? 4 : 3;
    if (all.size() - position < header) return std::nullopt;
    const std::size_t size = std::size_t{input[position + 1]} << 8 | input[position + 2];
    std::string_view rest = all.substr(position + header, size);
    position += (header + size + 3) / 4 * 4;

    const auto take = [&](std::size_t length) {
      const std::string_view field = rest.substr(0, length);
      rest.remove_prefix(field.size());
      return field;
    };
    // For fields that hold a text after its length, and maybe something else before both.
    const auto takeText = [&](std::size_t before) {
      return take(before < rest.size() ? before + 1 + static_cast<std::uint8_t>(rest[before]) : 0);
    };
    const std::string_view flags = take(2);
    if (flags.size() < 2) return std::nullopt;
    Row row;
    row[kKey] = take(flags[0] & kKeyIsZero ? 0 : 4);
    row[kInt] = take(flags[0] & kIntIsZero ? 0 : 4);
    row[kSigned] = take(4);
    row[kFloat] = take(4);
    row[kDouble] = takeText(4);
    row[kDate] = takeText(0);
    row[kCode] = take(kCodeLength);
    row[kName] = take(kNameLength);
    row[kAddress] = rest;
    rows.push_back(row);
  }
  if (rows.size() != kRows || position != all.size()) return std::nullopt;
  return rows;
}

void findAddressLengths(const std::vector<Row>& rows, TableParameters& parameters) {
  std::array<std::string, kTexts> full;
  for (std::size_t i = 0; i < kTexts; ++i) full[i] = fullAddress(i);
  for (const Row& row : rows) {
    std::string_view text = row[kAddress];
    auto found = std::find(full.begin(), full.end(), text);
    if (found == full.end()) {
      text = text.substr(std::min<std::size_t>(text.size(), 1));  // after its length
      found = std::find_if(full.begin(), full.end(), [&](const std::string& s) { return s.starts_with(text); });
    }
    if (found != full.end()) {
      parameters.addressLengths[static_cast<std::size_t>(found - full.begin())] =
          static_cast<std::uint8_t>(text.size());
    }
  }
}

/// Finds the state of the generator that shuffled a column, given the number of each row's value.
std::optional<std::uint32_t> findState(const std::vector<std::int64_t>& numbers, const ColumnValues& values) {
  std::vector<std::int64_t> numberOfRank(kRows);
  for (std::size_t i = 0; i < kRows; ++i) numberOfRank[i] = values.numberOf(values.at(i));

  // The last row got the value with the rank state % kRows, the one before it the value with the
  // rank nextState % (kRows - 1), and so on. Now and then a value has moved before, but hardly
  // ever within the first few.
  constexpr std::size_t kChecks = 12;
  for (std::size_t rank = 0; rank < kRows; ++rank) {
    if (numberOfRank[rank] != numbers.back()) continue;
    for (std::uint64_t state = rank; state < kModulus; state += kRows) {
      std::uint64_t next = state;
      std::size_t matches = 1;
      while (matches < kChecks) {
        next = nextRandom(next);
        if (numberOfRank[next % (kRows - matches)] != numbers[kRows - 1 - matches]) break;
        ++matches;
      }
      if (matches == kChecks) return static_cast<std::uint32_t>(state);
    }
  }
  return std::nullopt;
}

}  // namespace

std::optional<TableParameters> findTableParameters(ByteView input) {
  const auto rows = readRows(input);
  if (!rows) return std::nullopt;
  TableParameters parameters;
  findAddressLengths(*rows, parameters);
  std::vector<std::int64_t> numbers(kRows);
  for (std::size_t column = 0; column < kColumns; ++column) {
    const ColumnValues values(column, parameters);
    for (std::size_t i = 0; i < kRows; ++i) {
      numbers[i] = values.numberOf((*rows)[i][column]);
      if (numbers[i] < 0) return std::nullopt;
    }
    const auto state = findState(numbers, values);
    if (!state) return std::nullopt;
    parameters.states[column] = *state;
  }
  const Bytes table = makeTable(parameters);
  if (!std::equal(table.begin(), table.end(), input.begin(), input.end())) return std::nullopt;
  return parameters;
}

Bytes makeTable(const TableParameters& parameters, std::size_t limit) {
  // Even an empty row needs a block header and two flag bytes, padded to four bytes.
  if (limit / 8 < kRows) throw std::runtime_error("declared OSDB table too short");
  std::vector<ColumnValues> values;
  std::array<std::vector<std::uint32_t>, kColumns> ranks;
  for (std::size_t column = 0; column < kColumns; ++column) {
    values.emplace_back(column, parameters);
    ranks[column] = shuffledRanks(parameters.states[column]);
  }

  Bytes table;
  std::string row;
  for (std::size_t i = 0; i < kRows; ++i) {
    row.clear();
    for (std::size_t column = 0; column < kColumns; ++column) row += values[column].at(ranks[column][i]);
    const bool keyIsZero = values[kKey].at(ranks[kKey][i]).empty();
    const bool intIsZero = values[kInt].at(ranks[kInt][i]).empty();
    const bool addressIsShort = values[kAddress].at(ranks[kAddress][i]).size() != kMaxAddress;

    const std::size_t size = row.size() + 2;
    const auto blockSize = (size + 3 + 3) / 4 * 4;
    if (blockSize > limit - table.size()) throw std::runtime_error("OSDB row exceeds output size");
    const auto end = table.size() + blockSize;
    const auto sizeHigh = static_cast<std::uint8_t>(size >> 8);
    const auto sizeLow = static_cast<std::uint8_t>(size);
    if ((size + 3) % 4 == 0) {
      table.insert(table.end(), {kFullBlock, sizeHigh, sizeLow});
    } else {
      table.insert(table.end(), {kPaddedBlock, sizeHigh, sizeLow, static_cast<std::uint8_t>((4 - size % 4) % 4)});
    }
    table.push_back(static_cast<std::uint8_t>(kFlags | (keyIsZero ? kKeyIsZero : 0) | (intIsZero ? kIntIsZero : 0)));
    table.push_back(addressIsShort ? kAddressIsShort : 0);
    table.insert(table.end(), row.begin(), row.end());
    table.resize(end);
  }
  return table;
}

}  // namespace silpack::osdb
