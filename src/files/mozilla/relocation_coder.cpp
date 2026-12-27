#include "files/mozilla/relocation_coder.h"

#include <algorithm>
#include <bit>
#include <numeric>

#include "core/hash.h"

namespace silpack::mozilla {
namespace {

using std::uint32_t;
using std::uint64_t;

// Symbols below this one stand for sections.
constexpr uint32_t kFirstNamed = 14;

constexpr uint32_t kMaxGap = 253;
constexpr uint32_t kFarPlace = 254;
constexpr uint32_t kOtherSection = 255;

constexpr uint32_t kFarStep = 255;
constexpr std::int64_t kMaxStep = 127;

std::optional<uint64_t> lookUp(const std::unordered_map<uint64_t, uint64_t>& map, uint64_t key) {
  const auto found = map.find(key);
  return found == map.end() ? std::nullopt : std::optional(found->second);
}

}  // namespace

RelocationCoder::RelocationCoder(SymbolCoder& coder)
    : coder_(coder),
      gaps_({.bits = 8, .contexts = 9, .hints = kMatches, .aspects = {64}, .tableBits = 18}),
      sections_({.bits = 5, .contexts = 9, .hints = kMatches, .aspects = {64}, .tableBits = 12}),
      kinds_({.bits = 4, .contexts = 9, .hints = kMatches, .aspects = {64}, .tableBits = 18}),
      steps_({.bits = 8, .contexts = 9, .hints = kMatches, .aspects = {64}, .tableBits = 18}) {
  history_.resize(8);
  matches_[0].minLength = 2;
  matches_[1].minLength = 5;
  matches_[2].minLength = 12;
}

void RelocationCoder::code(std::vector<Relocation>& relocations, const Library& library, ByteView constants) {
  library_ = &library;
  constants_ = constants;
  constantsAddress_ = library.layout.section(".rconst").address;
  symbolOf_.clear();
  for (uint32_t i = 0; i < library.symbols.size(); ++i) symbolOf_.emplace(library.symbols[i].name, i);
  cursors_.fill(0);
  for (std::size_t i = 0; i < library.layout.sections().size(); ++i)
    cursors_[(i + 1) % kSections] = library.layout.sections()[i].address - 8;
  targets_ = {};
  section_ = 0;
  lastSymbol_ = kFirstNamed - 1;
  unusedSoFar_.clear();
  unusedNext_.clear();
  for (Relocation& relocation : relocations) {
    current_ = {};
    codePlace(relocation);
    codeSymbol(relocation);
    codeUnused(relocation);
    codeValue(relocation);
    finish(relocation);
  }
}

// Sorting depends only on the symbols. Each group with one symbol can be
// permuted independently, and most groups need no correction at all.
void RelocationCoder::codeOrder(std::vector<Relocation>& records, std::span<const uint32_t> positions) {
  const auto ordered = records;
  std::vector<uint32_t> actual(records.size()), index(records.size()), ranks(records.size());
  std::iota(actual.begin(), actual.end(), 0u);
  std::ranges::stable_sort(actual, {}, [&](uint32_t i) { return ordered[i].symbol; });
  for (uint32_t i = 0; i < actual.size(); ++i) index[actual[i]] = i;
  for (uint32_t i = 0; i < positions.size(); ++i) ranks[i] = index[positions[i]];
  for (std::size_t first = 0; first < actual.size();) {
    std::size_t end = first;
    bool displaced = false;
    while (end < actual.size() && ordered[actual[first]].symbol == ordered[actual[end]].symbol) {
      displaced |= ranks[actual[end]] != end;
      ++end;
    }
    const auto entries = std::span(actual).subspan(first, end - first);
    if (entries.size() > 1 && coder_.codeEvenly(displaced, 1)) {
      codePermutation(records, ordered, ranks, entries, static_cast<uint32_t>(first));
    } else {
      for (const auto i : entries) records[i] = ordered[i];
    }
    first = end;
  }
}

void RelocationCoder::codePermutation(std::vector<Relocation>& records,
                                      const std::vector<Relocation>& ordered,
                                      const std::vector<uint32_t>& ranks, std::span<const uint32_t> entries,
                                      uint32_t first) {
  const auto n = static_cast<uint32_t>(entries.size());
  std::vector<bool> used(n);
  uint32_t low = 0, high = 0, expected = 0;
  uint32_t run = 0;
  uint64_t recent = 0;
  for (uint32_t i = 0; i < n; ++i) {
    const std::size_t slot = entries[i];
    const uint32_t rank = ranks[slot] - first;
    // Expect the next unused entry following the last one we chose.
    uint32_t j = expected;
    while (j < n && used[j]) ++j;
    if (j >= n) j = low;
    const uint32_t shift = j > i ? j - i : i - j;
    const auto bucket = [](uint32_t x) { return static_cast<uint64_t>(std::bit_width(x)); };
    const uint64_t width = bucket(n);
    const uint64_t relation = (j > i) + (j == i) * 2u + (j == low) * 4u + (j == high) * 8u;
    const uint64_t history = recent & 0xFFFFFF;
    const uint64_t size = std::min(run, 15u);
    const uint64_t moves = bucket(high - low);
    const std::array<std::optional<uint64_t>, 12> facts = {relation,
                                                           hashOf({relation, size}),
                                                           hashOf({width, relation, size}),
                                                           hashOf({relation, bucket(shift)}),
                                                           hashOf({relation, moves}),
                                                           hashOf({size, bucket(shift)}),
                                                           recent & 255,
                                                           recent & 65535,
                                                           history,
                                                           recent & 0xFFFFFFFF,
                                                           hashOf({relation, size, recent & 255}),
                                                           hashOf({ordered[entries[j]].symbol, size})};
    const std::array<std::size_t, 3> aspects = {size, relation, width};
    orderModel_.begin(facts, {}, aspects);
    // Interleave positive and negative distances. Leave the last code for
    // more distant entries, and skip all values ruled out by earlier choices.
    const auto offsetCode = [&](uint32_t pos) { return pos >= j ? (pos - j) * 2 : (j - pos) * 2 - 1; };
    const uint32_t delta = offsetCode(rank);
    std::array<bool, 512> possible{};
    const auto allow = [&](uint32_t code) {
      for (uint32_t b = 256 + code; b; b >>= 1) possible[b] = true;
    };
    const uint32_t begin = j > 127 ? j - 127 : 0;
    const uint32_t end = std::min(n, j + 128);
    uint32_t options = 0;
    for (uint32_t pos = begin; pos < end; ++pos) {
      if (used[pos]) continue;
      allow(offsetCode(pos));
      ++options;
    }
    if (n - i > options) allow(255);
    const uint32_t code = coder_.codePossible(orderModel_, std::min(delta, 255u), possible);
    uint32_t value = 0;
    if (code == 255) {
      std::vector<uint32_t> remaining;
      remaining.reserve(n - i - options);
      uint32_t chosen = 0;
      for (uint32_t pos = low; pos < n; ++pos) {
        if (used[pos] || (pos >= begin && pos < end)) continue;
        if (pos == rank) chosen = static_cast<uint32_t>(remaining.size());
        remaining.push_back(pos);
      }
      // All remaining positions outside this window have equal weight.
      std::size_t from = 0, to = remaining.size();
      while (to > from + 1) {
        const auto mid = from + (to - from) / 2;
        const auto chance = static_cast<Probability>(((to - mid) * 4294967296ULL) / (to - from));
        if (coder_.codeBit(chosen >= mid, chance))
          from = mid;
        else
          to = mid;
      }
      value = remaining[from];
    } else {
      value = (code & 1) ? j - (code + 1) / 2 : j + code / 2;
    }

    records[slot] = ordered[entries[value]];
    used[value] = 1;
    while (low < n && used[low]) ++low;
    high = std::max(high, value + 1);
    expected = value + 1;
    recent = (recent << 8) | code;
    run = code == 0 ? run + 1 : 0;
  }
}

uint32_t RelocationCoder::codeUnit(BlendedSymbolModel& model, uint32_t value,
                                   std::initializer_list<uint64_t> contexts,
                                   std::array<std::optional<uint32_t>, kMatches> hints) {
  std::array<std::optional<uint64_t>, 9> all;
  std::size_t count = 0;
  for (const uint64_t context : contexts) all[count++] = context;
  std::array<Hint, kMatches> weighted;
  std::size_t longest = 0;
  for (std::size_t i = 0; i < kMatches; ++i) {
    if (matches_[i].position == 0) continue;
    weighted[i] = {hints[i], std::min<std::size_t>(matches_[i].length, 63)};
    longest = i * 16 + 1 + std::min<std::size_t>(matches_[i].length / 2, 14);
  }
  const std::array<std::size_t, 1> aspects = {longest};
  model.begin(all, weighted, aspects);
  return coder_.codeWith(model, value);
}

void RelocationCoder::codePlace(Relocation& relocation) {
  const auto codeGap = [&](bool afterSwitch) {
    const uint64_t distance = relocation.place - cursors_[section_ % kSections];
    uint32_t gap = kOtherSection;
    if (relocation.section == section_)
      gap = distance % 8 == 0 && distance / 8 - 1 <= kMaxGap ? static_cast<uint32_t>(distance / 8 - 1)
                                                             : kFarPlace;
    std::array<std::optional<uint32_t>, kMatches> hints;
    for (std::size_t i = 0; i < kMatches; ++i) hints[i] = history_[matches_[i].position].gap;
    const uint64_t where = hashOf({afterSwitch, section_});
    gap = codeUnit(gaps_, gap,
                   {hashOf({where, recent_[1]}), hashOf({where, past(1).gap, past(2).gap}),
                    hashOf({where, recent_[2]}), hashOf({where, recent_[3]}), hashOf({where, recent_[4]}),
                    hashOf({where}), hashOf({where, past(1).target}),
                    hashOf({where, std::min(past(1).target, kNamed), std::min(past(2).target, kNamed),
                            std::min(past(3).target, kNamed)}),
                    hashOf({where, section_, past(2).gap})},
                   hints);
    return gap;
  };
  uint32_t gap = codeGap(false);
  if (gap == kOtherSection) {
    section_ =
        codeUnit(sections_, relocation.section,
                 {section_, hashOf({section_, past(1).target}), hashOf({section_, past(2).target})}, {});
    gap = codeGap(true);
  }
  relocation.section = section_;
  uint64_t& cursor = cursors_[section_ % kSections];
  current_.gap = gap;
  relocation.place = gap <= kMaxGap ? cursor + 8 * (uint64_t{gap} + 1)
                                    : places_.code(coder_, relocation.place, 8, {cursor}, {section_});
  cursor = relocation.place;
}

void RelocationCoder::codeSymbol(Relocation& relocation) {
  std::array<std::optional<uint32_t>, kMatches> hints;
  std::array<std::optional<uint64_t>, kMatches> names;
  for (std::size_t i = 0; i < kMatches; ++i) {
    if (matches_[i].position == 0) continue;
    const uint32_t target = history_[matches_[i].position].target;
    hints[i] = std::min(target, kFirstNamed);
    if (target < kNamed) continue;
    const auto found = symbolOf_.find(target - kNamed);
    if (found != symbolOf_.end()) names[i] = found->second;
  }
  const uint64_t gap = current_.gap;
  const auto kindOf = [](uint32_t target) { return std::min(target, kNamed); };
  const uint64_t kinds2 = hashOf({kindOf(past(1).target), kindOf(past(2).target)});
  const uint64_t kinds4 = hashOf({kinds2, kindOf(past(3).target), kindOf(past(4).target)});
  const uint32_t kind =
      codeUnit(kinds_, std::min(relocation.symbol, kFirstNamed),
               {hashOf({gap, kindOf(past(1).target)}), hashOf({gap, kinds2}), hashOf({gap, kinds4}),
                hashOf({gap, recent_[1]}), hashOf({gap, recent_[2]}), hashOf({gap, recent_[3]}),
                hashOf({gap, recent_[4]}), hashOf({section_, kinds4, past(1).gap, past(2).gap}),
                hashOf({section_, gap})},
               hints);
  if (kind < kFirstNamed) {
    relocation.symbol = kind;
    current_.target = kind;
  } else {
    const auto next = [&](uint32_t steps) { return std::optional<uint64_t>(lastSymbol_ + steps); };
    relocation.symbol = static_cast<uint32_t>(
        symbols_.code(coder_, relocation.symbol, 2, {names[2], names[1], names[0], next(1), next(2), next(0)},
                      {hashOf({gap, recent_[1]}), hashOf({gap, kinds4}), hashOf({gap, recent_[2]})}));
    lastSymbol_ = relocation.symbol;
    current_.target =
        kNamed +
        (relocation.symbol < library_->symbols.size() ? library_->symbols[relocation.symbol].name : 0);
  }
  relocation.type = static_cast<uint32_t>(types_.code(coder_, relocation.type, 1, {2}, {kind}));
}

void RelocationCoder::codeUnused(Relocation& relocation) {
  constexpr std::size_t kPeriod = 16;
  const std::size_t count = unusedSoFar_.size();
  const uint32_t last = count > 0 ? unusedSoFar_.back() : 0;
  const auto next = unusedNext_.find(last);
  const std::optional<uint64_t> follower =
      next == unusedNext_.end() ? std::nullopt : std::optional<uint64_t>(next->second);
  const std::optional<uint64_t> periodic =
      count >= kPeriod ? std::optional<uint64_t>(unusedSoFar_[count - kPeriod]) : std::nullopt;
  relocation.unused = static_cast<uint32_t>(
      unused_.code(coder_, relocation.unused, 4, {follower, periodic, 0, last}, {last != 0, hashOf({last})}));
  unusedNext_[last] = relocation.unused;
  unusedSoFar_.push_back(relocation.unused);
}

void RelocationCoder::codeValue(Relocation& relocation) {
  if (relocation.section == 0) return;
  if (relocation.symbol >= kFirstNamed && relocation.symbol < library_->symbols.size()) {
    const Symbol& symbol = library_->symbols[relocation.symbol];
    const auto found = lastValue_.find(symbol.name);
    const std::optional<uint64_t> before =
        found == lastValue_.end() ? std::nullopt : std::optional(found->second);
    relocation.value = values_.code(coder_, relocation.value, 8, {symbol.value, before, 0},
                                    {symbol.section, relocation.symbol, symbol.name});
    lastValue_[symbol.name] = relocation.value;
    return;
  }
  const auto& sections = library_->layout.sections();
  const uint64_t address =
      relocation.symbol < library_->symbols.size() ? library_->symbols[relocation.symbol].value : 0;
  const auto found = std::ranges::find_if(sections, [&](const Section& s) { return s.contains(address); });
  static const Section kNone;
  relocation.value = codePointer(relocation, found == sections.end() ? kNone : *found);
}

std::optional<uint64_t> RelocationCoder::nextString(uint64_t address) const {
  const uint64_t offset = address - constantsAddress_;
  if (offset >= constants_.size()) return std::nullopt;
  const auto begin = constants_.begin() + static_cast<std::ptrdiff_t>(offset);
  const auto end = std::find(begin, constants_.end(), 0);
  const auto next = std::find_if(end, constants_.end(), [](std::uint8_t byte) { return byte != 0; });
  return constantsAddress_ + static_cast<uint64_t>(next - constants_.begin());
}

uint64_t RelocationCoder::codePointer(const Relocation& relocation, const Section& section) {
  Target& target = targets_[relocation.symbol % kSections];
  if (target.last == 0) target.last = section.address;
  const bool isCode = section.name == ".text";
  const auto& procedures = library_->procedures;
  const auto procedureAfter = [&](uint64_t address) { return std::ranges::upper_bound(procedures, address); };
  std::optional<uint64_t> next = target.last + 8;
  if (isCode) {
    const auto found = procedureAfter(target.last);
    next = found == procedures.end() ? std::nullopt : std::optional(*found);
  } else if (section.name == ".rconst") {
    next = nextString(target.last);
  }
  std::optional<uint64_t> matched;
  for (const Match& match : matches_) {
    if (match.position > 0 && history_[match.position].target == relocation.symbol)
      matched = relocation.place + history_[match.position].distance;
  }
  const uint64_t about = hashOf({relocation.symbol, current_.gap});
  const auto guess = pointers_.codeGuess(
      coder_, relocation.value,
      {lookUp(target.nextAfter2, hashOf({target.last, target.beforeLast})), lookUp(target.next, target.last),
       next, matched, relocation.place + target.distance, target.last, target.beforeLast},
      {about, hashOf({about, recent_[1]}), hashOf({about, recent_[2]}), hashOf({about, recent_[3]}),
       hashOf({relocation.symbol, pointers_.lastChoice()})});
  uint64_t value = guess.value_or(0);
  if (!guess) {
    // Not one of the guesses, but probably close to the last one.
    const auto indexOf = [&](uint64_t address) {
      return isCode ? procedureAfter(address) - procedures.begin() : static_cast<std::ptrdiff_t>(address / 8);
    };
    const std::int64_t base = indexOf(target.last);
    const std::int64_t step = indexOf(relocation.value) - base;
    const bool exact =
        isCode ? std::ranges::binary_search(procedures, relocation.value) : relocation.value % 8 == 0;
    const bool isNear = exact && step >= -kMaxStep && step <= kMaxStep;
    const uint32_t coded = codeUnit(steps_, isNear ? static_cast<uint32_t>(step + kMaxStep) : kFarStep,
                                    {relocation.symbol, about, hashOf({about, recent_[1]}),
                                     hashOf({about, recent_[2]}), hashOf({about, recent_[3]})},
                                    {});
    if (coded != kFarStep) {
      const std::int64_t index = base + coded - kMaxStep;
      value = isCode ? (index > 0 && index <= std::ssize(procedures)
                            ? procedures[static_cast<std::size_t>(index - 1)]
                            : 0)
                     : static_cast<uint64_t>(index) * 8;
    } else {
      value = section.address +
              places_.code(coder_, relocation.value - section.address, 8, {}, {relocation.symbol});
    }
  }
  target.nextAfter2[hashOf({target.last, target.beforeLast})] = value;
  target.next[target.last] = value;
  target.beforeLast = target.last;
  target.last = value;
  target.distance = value - relocation.place;
  return value;
}

void RelocationCoder::finish(const Relocation& relocation) {
  current_.distance = relocation.value - relocation.place;
  history_.push_back(current_);
  for (std::size_t i = recent_.size() - 1; i > 0; --i) recent_[i] = 0;
  uint64_t hash = 0;
  std::size_t age = 0;
  for (Match& match : matches_) {
    if (match.position > 0) {
      const Past& guess = history_[match.position];
      const bool right = guess.gap == current_.gap && guess.target == current_.target;
      match.length = right ? match.length + 1 : 0;
      match.position = right || match.minLength > 2 ? match.position + 1 : 0;
    }
    for (; age < match.minLength && age + 1 < history_.size(); ++age)
      hash = hashOf({hash, past(age + 1).gap, past(age + 1).target});
    std::size_t& last = match.lastSeen[hash];
    if (last > 0 && (match.position == 0 || match.length < match.minLength)) {
      match.position = last;
      match.length = match.minLength;
    }
    last = history_.size();
  }
  for (std::size_t i = 1; i < recent_.size(); ++i)
    recent_[i] = hashOf({recent_[i - 1], past(i).gap, past(i).target});
}

}  // namespace silpack::mozilla
