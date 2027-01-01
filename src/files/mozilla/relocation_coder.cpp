#include "files/mozilla/relocation_coder.h"

#include <algorithm>
#include <bit>
#include <charconv>
#include <initializer_list>
#include <numeric>
#include <string>
#include <string_view>
#include <utility>

#include "core/hash.h"
#include "core/little_endian.h"
#include "core/map.h"
#include "core/sort.h"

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

}  // namespace

// Linkages within one object. Compute only from already known symbol names,
// procedure locations, constants and previously decoded relocations.
class RelocationCoder::ClassLinks {
 public:
  ClassLinks(const Library& object, ByteView constants, ByteView code)
      : lib_(object), constants_(constants), base_(lib_.layout.section(".rconst").address) {
    for (uint32_t i = 0; i < lib_.names.size(); ++i) names_.emplace(lib_.names[i], i);
    info_ = index({"__vtbl_3std9type_info__3std"});
    HashMap<std::string_view, uint64_t> primary;
    for (uint32_t i = 0; i < lib_.symbols.size(); ++i) {
      const auto& sym = lib_.symbols[i];
      const auto tag = lib_.names[i];
      if (sym.section != 0xFF02) continue;
      // Runtime type records frequently have a self pointer just before them.
      if (tag.starts_with("__T_")) {
        pointers_[sym.value - 8] = {1, sym.value};
        symbols_[sym.value] = info_;
      }
      if (tag.starts_with("__vtbl_")) primary[tag.substr(7)] = sym.value;
    }
    // A secondary table dispatches through short wrappers that adjust the
    // receiver and branch into the primary method after global pointer setup.
    const auto text = lib_.layout.section(".text").address;
    for (const auto ptr : lib_.procedures) {
      const auto offset = ptr - text;
      if (offset >= code.size() || code.size() - offset < 24) continue;
      const auto adjust = readLittleEndian(code, offset + 16, 4);
      const auto branch = readLittleEndian(code, offset + 20, 4);
      if (adjust >> 16 != 0x2210 || branch >> 21 != 0x61F) continue;
      const auto dest = ptr + 24 + 4 * (((branch & 0x1FFFFF) ^ 0x100000) - 0x100000);
      wrappers_[dest].emplace_back(static_cast<std::int16_t>(adjust), ptr);
    }
    // In a secondary table name, skip length-prefixed base names to find the owner.
    for (uint32_t i = 0; i < lib_.symbols.size(); ++i) {
      if (lib_.symbols[i].section != 0xFF02 || !lib_.names[i].starts_with("__vtbl_")) continue;
      const auto path = lib_.names[i].substr(7);
      const auto table = lib_.symbols[i].value;
      auto last = path;
      while (!last.empty()) {
        std::size_t n = 0;
        const auto number = std::from_chars(last.data(), last.data() + last.size(), n);
        if (number.ec != std::errc{} || n >= static_cast<std::size_t>(last.data() + last.size() - number.ptr))
          break;
        last.remove_prefix(static_cast<std::size_t>(number.ptr - last.data()) + n);
      }
      if (path == last) {
        const auto rtti = address({"__T_", last});
        if (rtti) pointers_[table - 8] = {2, rtti - 16};
        pointers_[table] = {3, address({"QueryInterface__", last, "XRC4nsIDPPv"})};
        pointers_[table + 8] = {4, address({"AddRef__", last, "Xv"})};
        pointers_[table + 16] = {5, address({"Release__", last, "Xv"})};
      } else if (const auto entry = primary.find(last); entry != primary.end()) {
        for (unsigned j = 0; j < 3; ++j) secondary_[table + j * 8] = entry->second + j * 8;
      }
    }
  }

  // The type_info vtable entry is followed by a pointer to the class
  // name, a named exception signature and, often, the destructor.
  void observe(const Relocation& r) {
    if (r.symbolIndex == info_ && info_) classNameAt_ = r.relocationAddress + 8;
    if (r.relocationAddress == classNameAt_ && r.value - base_ < constants_.size()) {
      const auto offset = r.value - base_;
      const std::string_view pool(reinterpret_cast<const char*>(constants_.data()) + offset,
                                  std::min<std::size_t>(constants_.size() - offset, 256));
      const auto owner = pool.substr(0, pool.find('\0'));
      const auto length = std::to_string(owner.size());
      symbols_[r.relocationAddress + 8] = index({"__cxxexsig", length, owner});
      const auto dtor = address({"__dt__", length, owner, "Xv"});
      if (dtor) pointers_[r.relocationAddress + 16] = {6, dtor};
    }
    // The third section symbol is normally .text.
    if (r.symbolIndex == 3) {
      seen_[r.relocationAddress] = r.value;
      used_.insert(r.value);
    }
  }

  uint32_t symbol(uint64_t p) const {
    const auto i = symbols_.find(p);
    return i == symbols_.end() ? 0 : i->second;
  }

  std::pair<unsigned, uint64_t> pointer(uint64_t p) const {
    if (const auto i = pointers_.find(p); i != pointers_.end()) return i->second;
    // Pick the unused wrapper with the smallest negative adjustment in magnitude.
    if (const auto i = secondary_.find(p); i != secondary_.end()) {
      if (const auto j = seen_.find(i->second); j != seen_.end()) {
        std::pair<int, uint64_t> best{-65536, 0};
        for (uint64_t target : {j->second, j->second + 16}) {
          if (const auto k = wrappers_.find(target); k != wrappers_.end())
            for (auto wrapper : k->second)
              if (!used_.contains(wrapper.second)) best = std::max(best, wrapper);
        }
        return {7, best.second};
      }
    }
    return {};
  }

 private:
  // The map keys still refer to the library. Reuse one buffer for temporary lookup names.
  [[gnu::noinline]] uint32_t index(std::initializer_list<std::string_view> parts) {
    key_.clear();
    for (const auto part : parts) key_.append(part);
    const auto it = names_.find(key_);
    return it == names_.end() ? 0 : it->second;
  }
  uint64_t address(std::initializer_list<std::string_view> parts) {
    const auto id = index(parts);
    return id ? lib_.symbols[id].value : 0;
  }
  std::string key_;
  const Library& lib_;
  ByteView constants_;
  uint64_t base_ = 0, classNameAt_ = 0;
  uint32_t info_ = 0;
  HashMap<std::string_view, uint32_t> names_;
  HashMap<uint64_t, uint32_t> symbols_;
  HashMap<uint64_t, std::pair<unsigned, uint64_t>> pointers_;
  HashMap<uint64_t, uint64_t> secondary_, seen_;
  HashMap<uint64_t, Array<std::pair<int, uint64_t>>> wrappers_;
  HashSet<uint64_t> used_;
};

RelocationCoder::RelocationCoder(SymbolCoder& coder)
    : coder_(coder),
      gaps_({.bits = 8, .contexts = 9, .hints = kMatches, .mixerContextSizes = {64}, .tableBits = 18}),
      sections_({.bits = 5, .contexts = 9, .hints = kMatches, .mixerContextSizes = {64}, .tableBits = 12}),
      kinds_({.bits = 4, .contexts = 9, .hints = kMatches, .mixerContextSizes = {64}, .tableBits = 18}),
      steps_({.bits = 8, .contexts = 9, .hints = kMatches, .mixerContextSizes = {64}, .tableBits = 18}) {
  history_.resize(8);
  matches_[0].minLength = 2;
  matches_[1].minLength = 5;
  matches_[2].minLength = 12;
}

void RelocationCoder::code(Array<Relocation>& relocations, const Library& library, ByteView constants,
                           ByteView code) {
  ClassLinks links(library, constants, code);
  library_ = &library;
  constants_ = constants;
  constantsAddress_ = library.layout.section(".rconst").address;
  symbolOf_.clear();
  for (uint32_t i = 0; i < library.symbols.size(); ++i) symbolOf_.emplace(library.symbols[i].nameId, i);
  cursors_.fill(0);
  for (std::size_t i = 0; i < library.layout.sections().size(); ++i)
    cursors_[(i + 1) % kSections] = library.layout.sections()[i].address - 8;
  targets_ = {};
  section_ = 0;
  lastSymbol_ = kFirstNamed - 1;
  unusedSoFar_.clear();
  unusedNext_.clear();
  unusedHistory_.startLibrary();
  for (Relocation& relocation : relocations) {
    current_ = {};
    codePlace(relocation);
    codeSymbol(relocation, links);
    codeUnused(relocation);
    codeValue(relocation, links);
    finish(relocation);
    links.observe(relocation);
  }
}

// Sorting depends only on the symbols. Each group with one symbol can be
// permuted independently, and most groups need no correction at all.
void RelocationCoder::codeOrder(Array<Relocation>& records, std::span<const uint32_t> positions) {
  const auto ordered = records;
  Array<uint32_t> actual(records.size()), index(records.size()), ranks(records.size());
  std::iota(actual.begin(), actual.end(), 0u);
  stableSort(actual, {}, [&](uint32_t i) { return ordered[i].symbolIndex; });
  for (uint32_t i = 0; i < actual.size(); ++i) index[actual[i]] = i;
  for (uint32_t i = 0; i < positions.size(); ++i) ranks[i] = index[positions[i]];
  for (std::size_t first = 0; first < actual.size();) {
    std::size_t end = first;
    bool displaced = false;
    while (end < actual.size() && ordered[actual[first]].symbolIndex == ordered[actual[end]].symbolIndex) {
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

void RelocationCoder::codePermutation(Array<Relocation>& records, const Array<Relocation>& ordered,
                                      const Array<uint32_t>& ranks, std::span<const uint32_t> entries,
                                      uint32_t first) {
  const auto n = static_cast<uint32_t>(entries.size());
  Array<bool> used(n);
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
                                                           hashOf({ordered[entries[j]].symbolIndex, size})};
    const std::array<std::size_t, 3> mixerContexts = {size, relation, width};
    orderModel_.begin(facts, {}, mixerContexts);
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
      Array<uint32_t> remaining;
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
        const auto probability = static_cast<BitProbability32>(((to - mid) * 4294967296ULL) / (to - from));
        if (coder_.codeBit(chosen >= mid, probability))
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

uint32_t RelocationCoder::codeUnit(ContextMixingSymbolModel& model, uint32_t value,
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
  const std::array<std::size_t, 1> mixerContexts = {longest};
  model.begin(all, weighted, mixerContexts);
  return coder_.codeWith(model, value);
}

void RelocationCoder::codePlace(Relocation& relocation) {
  const auto codeGap = [&](bool afterSwitch) {
    const uint64_t distance = relocation.relocationAddress - cursors_[section_ % kSections];
    uint32_t gap = kOtherSection;
    if (relocation.sectionNumber == section_)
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
        codeUnit(sections_, relocation.sectionNumber,
                 {section_, hashOf({section_, past(1).target}), hashOf({section_, past(2).target})}, {});
    gap = codeGap(true);
  }
  relocation.sectionNumber = section_;
  uint64_t& cursor = cursors_[section_ % kSections];
  current_.gap = gap;
  relocation.relocationAddress =
      gap <= kMaxGap ? cursor + 8 * (uint64_t{gap} + 1)
                     : places_.code(coder_, relocation.relocationAddress, 8, {cursor}, {section_});
  cursor = relocation.relocationAddress;
}

void RelocationCoder::codeSymbol(Relocation& relocation, const ClassLinks& links) {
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
      codeUnit(kinds_, std::min(relocation.symbolIndex, kFirstNamed),
               {hashOf({gap, kindOf(past(1).target)}), hashOf({gap, kinds2}), hashOf({gap, kinds4}),
                hashOf({gap, recent_[1]}), hashOf({gap, recent_[2]}), hashOf({gap, recent_[3]}),
                hashOf({gap, recent_[4]}), hashOf({section_, kinds4, past(1).gap, past(2).gap}),
                hashOf({section_, gap})},
               hints);
  if (kind < kFirstNamed) {
    relocation.symbolIndex = kind;
    current_.target = kind;
  } else {
    const auto next = [&](uint32_t steps) { return std::optional<uint64_t>(lastSymbol_ + steps); };
    const auto name = links.symbol(relocation.relocationAddress);
    if (name && bias_[0].code(coder_, name == relocation.symbolIndex))
      relocation.symbolIndex = name;
    else
      relocation.symbolIndex = static_cast<uint32_t>(symbols_.code(
          coder_, relocation.symbolIndex, 2, {names[2], names[1], names[0], next(1), next(2), next(0)},
          {hashOf({gap, recent_[1]}), hashOf({gap, kinds4}), hashOf({gap, recent_[2]})}));
    lastSymbol_ = relocation.symbolIndex;
    current_.target = kNamed + (relocation.symbolIndex < library_->symbols.size()
                                    ? library_->symbols[relocation.symbolIndex].nameId
                                    : 0);
  }
  relocation.type = static_cast<uint32_t>(types_.code(coder_, relocation.type, 1, {2}, {kind}));
}

void RelocationCoder::codeUnused(Relocation& relocation) {
  constexpr std::size_t kPeriod = 16;
  const std::size_t count = unusedSoFar_.size();
  const uint32_t last = count > 0 ? unusedSoFar_.back() : 0;
  auto [next, inserted] = unusedNext_.try_emplace(last);
  const std::optional<uint64_t> follower = inserted ? std::nullopt : std::optional<uint64_t>(next->second);
  const std::optional<uint64_t> periodic =
      count >= kPeriod ? std::optional<uint64_t>(unusedSoFar_[count - kPeriod]) : std::nullopt;
  const auto [two, four] = unusedHistory_.predict(last);
  relocation.unused = static_cast<uint32_t>(unused_.code(
      coder_, relocation.unused, 4, {follower, periodic, 0, last, two, four}, {last != 0, hashOf({last})}));
  unusedHistory_.observe(last, relocation.unused);
  next->second = relocation.unused;
  unusedSoFar_.push_back(relocation.unused);
}

void RelocationCoder::codeValue(Relocation& relocation, const ClassLinks& links) {
  if (relocation.sectionNumber == 0) return;
  if (relocation.symbolIndex >= kFirstNamed && relocation.symbolIndex < library_->symbols.size()) {
    const Symbol& symbol = library_->symbols[relocation.symbolIndex];
    auto [entry, inserted] = lastValue_.try_emplace(symbol.nameId);
    const std::optional<uint64_t> before = inserted ? std::nullopt : std::optional(entry->second);
    relocation.value = values_.code(coder_, relocation.value, 8, {symbol.value, before, 0},
                                    {symbol.section, relocation.symbolIndex, symbol.nameId});
    entry->second = relocation.value;
    return;
  }
  const auto& sections = library_->layout.sections();
  const uint64_t address =
      relocation.symbolIndex < library_->symbols.size() ? library_->symbols[relocation.symbolIndex].value : 0;
  const auto found = std::ranges::find_if(sections, [&](const Section& s) { return s.contains(address); });
  static const Section kNone;
  relocation.value = codePointer(relocation, found == sections.end() ? kNone : *found, links);
}

std::optional<uint64_t> RelocationCoder::nextString(uint64_t address) const {
  const uint64_t offset = address - constantsAddress_;
  if (offset >= constants_.size()) return std::nullopt;
  const auto begin = constants_.begin() + static_cast<std::ptrdiff_t>(offset);
  const auto end = std::find(begin, constants_.end(), 0);
  const auto next = std::find_if(end, constants_.end(), [](std::uint8_t byte) { return byte != 0; });
  return constantsAddress_ + static_cast<uint64_t>(next - constants_.begin());
}

uint64_t RelocationCoder::codePointer(const Relocation& relocation, const Section& section,
                                      const ClassLinks& links) {
  Target& target = targets_[relocation.symbolIndex % kSections];
  if (target.last == 0) target.last = section.address;
  const bool isCode = section.name() == ".text";
  const auto& procedures = library_->procedures;
  const auto procedureAfter = [&](uint64_t address) { return std::ranges::upper_bound(procedures, address); };
  std::optional<uint64_t> next = target.last + 8;
  const auto afterLast = isCode ? procedureAfter(target.last) : procedures.end();
  if (isCode) {
    next = afterLast == procedures.end() ? std::nullopt : std::optional(*afterLast);
  } else if (section.name() == ".rconst") {
    next = nextString(target.last);
  }
  std::optional<uint64_t> matched;
  for (const Match& match : matches_) {
    if (match.position > 0 && history_[match.position].target == relocation.symbolIndex)
      matched = relocation.relocationAddress + history_[match.position].distance;
  }
  const uint64_t about = hashOf({relocation.symbolIndex, current_.gap});
  const auto [kind, hint] = links.pointer(relocation.relocationAddress);
  // Read the old predictions once, then replace them after coding the value.
  auto [two, newPair] = target.nextAfter2.try_emplace(hashOf({target.last, target.beforeLast}));
  auto [one, newSingle] = target.next.try_emplace(target.last);
  std::optional<uint64_t> guess;
  if (hint && bias_[kind].code(coder_, hint == relocation.value))
    guess = hint;
  else
    guess = pointers_.codeGuess(
        coder_, relocation.value,
        {newPair ? std::nullopt : std::optional(two->second),
         newSingle ? std::nullopt : std::optional(one->second), next, matched,
         relocation.relocationAddress + target.distance, target.last, target.beforeLast,
         relocation.symbolIndex == 7 ? std::optional(relocation.relocationAddress + 8) : std::nullopt},
        {about, hashOf({about, recent_[1]}), hashOf({about, recent_[2]}), hashOf({about, recent_[3]}),
         hashOf({relocation.symbolIndex, pointers_.lastChoice()})});
  uint64_t value = guess.value_or(0);
  if (!guess) {
    // Not one of the guesses, but probably close to the last one.
    // The upper bound supplies both the procedure index and an exact-match test,
    // even if more than one procedure has the same address.
    const auto after = isCode ? procedureAfter(relocation.value) : procedures.end();
    const std::int64_t base =
        isCode ? afterLast - procedures.begin() : static_cast<std::int64_t>(target.last / 8);
    const auto indexOfValue =
        isCode ? after - procedures.begin() : static_cast<std::int64_t>(relocation.value / 8);
    const std::int64_t step = indexOfValue - base;
    const bool exact =
        isCode ? after != procedures.begin() && after[-1] == relocation.value : relocation.value % 8 == 0;
    const bool isNear = exact && step >= -kMaxStep && step <= kMaxStep;
    const uint32_t coded = codeUnit(steps_, isNear ? static_cast<uint32_t>(step + kMaxStep) : kFarStep,
                                    {relocation.symbolIndex, about, hashOf({about, recent_[1]}),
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
              places_.code(coder_, relocation.value - section.address, 8, {}, {relocation.symbolIndex});
    }
  }
  two->second = value;
  one->second = value;
  target.beforeLast = target.last;
  target.last = value;
  target.distance = value - relocation.relocationAddress;
  return value;
}

void RelocationCoder::finish(const Relocation& relocation) {
  current_.distance = relocation.value - relocation.relocationAddress;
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
