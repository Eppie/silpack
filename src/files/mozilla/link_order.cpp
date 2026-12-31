#include "files/mozilla/link_order.h"

#include <algorithm>
#include <cstddef>
#include <map>
#include <numeric>
#include <random>
#include <utility>

namespace silpack::mozilla {
namespace {

/// Quicksort as in the seventh edition of UNIX: the middle element is the pivot, and everything
/// equal to it gathers around it.
template <typename T, typename Key>
std::pair<std::size_t, std::size_t> partitionGroup(std::span<T> items, Key key) {
  const auto rotate = [&](std::size_t a, std::size_t b, std::size_t c) {
    const T first = items[a];
    items[a] = items[c];
    items[c] = items[b];
    items[b] = first;
  };
  std::size_t low = items.size() / 2;  // items[low..high] are equal to the pivot
  std::size_t high = low;
  std::size_t left = 0;
  std::size_t right = items.size() - 1;
  bool goesLeft = true;
  for (;;) {
    if (goesLeft && left < low) {
      if (key(items[left]) == key(items[low])) {
        std::swap(items[left], items[--low]);
        continue;
      }
      if (key(items[left]) < key(items[low])) {
        ++left;
        continue;
      }
    }
    goesLeft = false;
    if (right > high) {
      if (key(items[high]) == key(items[right])) {
        std::swap(items[++high], items[right]);
      } else if (key(items[high]) < key(items[right])) {
        --right;
      } else if (left == low) {
        rotate(left, ++high, right);
        left = ++low;
      } else {
        std::swap(items[left++], items[right--]);
        goesLeft = true;
      }
      continue;
    }
    if (left == low) break;
    rotate(right, --low, left);
    right = --high;
    goesLeft = true;
  }
  return {low, high + 1};
}

template <typename T, typename Key>
void quicksort(std::span<T> items, Key key) {
  while (items.size() > 1) {
    const auto [low, after] = partitionGroup(items, key);
    quicksort(items.first(low), key);
    items = items.subspan(after);
  }
}

/// How relocations move when they are sorted only depends on their symbols. So for any guess at the
/// order before that, its symbols tell where each relocation came from. Guesses and results are
/// numbers of relocations in `sorted`.
std::vector<std::uint32_t> undoSort(std::span<const Relocation> sorted,
                                    std::span<const std::uint32_t> guess) {
  struct Item {
    std::uint32_t symbolIndex;
    std::uint32_t origin;
  };
  std::vector<Item> items(guess.size());
  for (std::uint32_t i = 0; i < items.size(); ++i) items[i] = {sorted[guess[i]].symbolIndex, i};
  quicksort(std::span(items), [](const Item& item) { return item.symbolIndex; });
  std::vector<std::uint32_t> order(items.size());
  for (std::uint32_t i = 0; i < items.size(); ++i) order[items[i].origin] = i;
  return order;
}

/// Counts the places that come after a later one of the same section.
std::size_t countDescents(std::span<const Relocation> sorted, std::span<const std::uint32_t> order) {
  std::map<std::uint32_t, std::uint64_t> last;
  std::size_t descents = 0;
  for (const std::uint32_t number : order) {
    std::uint64_t& place = last[sorted[number].sectionNumber];
    descents += sorted[number].relocationAddress < place;
    place = sorted[number].relocationAddress;
  }
  return descents;
}

// Looks for the order of the linker. Most places are in one section, and ascend there. What is
// unknown is after how many of those each place of the other sections comes. Usually there are only
// a few points where the linker went on to another section and back.
class LinkOrderSearch {
 public:
  explicit LinkOrderSearch(std::span<const Relocation> sorted);

  /// Returns the numbers of the relocations in `sorted`, in the best order found.
  std::vector<std::uint32_t> run(std::vector<std::uint32_t>& guess, LinkSections sections);

 private:
  struct Item {
    std::uint32_t symbolIndex;
    std::uint32_t number;
  };
  // A place outside of the main section.
  struct Other {
    std::uint32_t number;
    std::size_t position;  // how many of the main section come before it
  };
  // A change of some positions, so that it can be undone.
  struct Move {
    std::size_t begin = 0;
    std::size_t end = 0;
    std::size_t before = 0;
  };

  void guessPositions();
  void findBorders();
  std::vector<std::uint32_t> order() const;
  void arrange();
  /// How many relocations are in the right place after sorting.
  std::size_t score();
  bool moveSome(Move& move);
  void undo(const Move& move);

  bool sameChunk(std::size_t a, std::size_t b) const {
    return others_[a].position == others_[b].position && sectionOf(a) == sectionOf(b);
  }
  std::uint32_t sectionOf(std::size_t other) const { return sorted_[others_[other].number].sectionNumber; }
  std::pair<std::size_t, std::size_t> layerScore(unsigned depth, bool keepRoot);
  void placeSmallData(std::uint32_t smallData);
  void refine(std::vector<std::uint32_t>& guess, std::vector<std::uint32_t>& result, std::size_t descents,
              LinkSections sections);
  static constexpr std::size_t kStartupPlaces = 4;
  bool preferBoundaries_ = false;

  std::size_t random(std::size_t limit) { return random_() % limit; }

  std::span<const Relocation> sorted_;
  std::vector<std::uint32_t> main_;
  std::vector<Other> others_;  // by section and place
  static constexpr std::size_t kNoRank = ~std::size_t{0};
  std::vector<std::size_t> rank_;     // of each relocation in the main section, or kNoRank
  std::vector<std::size_t> borders_;  // positions where an input file may begin
  std::vector<char> startsChunk_;     // for each of the others: whether a file may begin with it
  std::vector<Item> items_;
  bool usesNeighbors_ = false;  // whether moves may go by the neighbors in `sorted`
  std::mt19937 random_{1};
};

LinkOrderSearch::LinkOrderSearch(std::span<const Relocation> sorted)
    : sorted_(sorted), items_(sorted.size()) {
  std::vector<std::uint32_t> numbers(sorted.size());
  std::iota(numbers.begin(), numbers.end(), 0);
  std::ranges::stable_sort(numbers, {}, [&](std::uint32_t i) {
    return std::pair(sorted[i].sectionNumber, sorted[i].relocationAddress);
  });
  std::map<std::uint32_t, std::size_t> counts;
  for (const Relocation& relocation : sorted) ++counts[relocation.sectionNumber];
  const auto most = std::ranges::max_element(counts, {}, [](const auto& entry) { return entry.second; });
  for (const std::uint32_t number : numbers) {
    if (sorted[number].sectionNumber == most->first) {
      main_.push_back(number);
    } else {
      others_.push_back({number, 0});
    }
  }
}

// Input files with later code also have later data. So the pointers in the main section mostly
// ascend, and a pointer from elsewhere fits in between.
void LinkOrderSearch::guessPositions() {
  // Pointers with the same upper half point to the same part of the library.
  struct Pointer {
    std::uint64_t value;
    std::size_t position;
  };
  const auto part = [&](std::uint32_t number) { return sorted_[number].symbolIndex; };
  std::map<std::uint32_t, std::vector<Pointer>> ascending;
  for (std::size_t i = 0; i < main_.size(); ++i)
    ascending[part(main_[i])].push_back({sorted_[main_[i]].value, i});
  for (auto& [symbolIndex, pointers] : ascending) {
    // Keeps the longest series that ascends.
    std::vector<std::size_t> ends;
    std::vector<std::size_t> previous(pointers.size());
    for (std::size_t i = 0; i < pointers.size(); ++i) {
      const auto end = std::ranges::upper_bound(ends, pointers[i].value, {},
                                                [&](std::size_t e) { return pointers[e].value; });
      previous[i] = end == ends.begin() ? i : *(end - 1);
      if (end == ends.end()) {
        ends.push_back(i);
      } else {
        *end = i;
      }
    }
    std::vector<Pointer> kept;
    for (std::size_t i = ends.back();; i = previous[i]) {
      kept.push_back(pointers[i]);
      if (previous[i] == i) break;
    }
    std::ranges::reverse(kept);
    pointers = std::move(kept);
  }

  constexpr std::size_t kFewest = 3;
  std::size_t limit = main_.size();
  for (std::size_t i = others_.size(); i-- > 0;) {
    if (i + 1 < others_.size() && sectionOf(i) != sectionOf(i + 1)) limit = main_.size();
    const auto found = ascending.find(part(others_[i].number));
    if (found != ascending.end() && found->second.size() >= kFewest) {
      const auto next =
          std::ranges::upper_bound(found->second, sorted_[others_[i].number].value, {}, &Pointer::value);
      if (next != found->second.end()) limit = std::min(limit, next->position);
    }
    others_[i].position = *std::ranges::lower_bound(borders_, limit);
  }
}

void LinkOrderSearch::findBorders() {
  rank_.assign(sorted_.size(), kNoRank);
  for (std::size_t i = 0; i < main_.size(); ++i) rank_[main_[i]] = i;
  constexpr std::uint64_t kSmallestGap = 0x18;
  borders_ = {0};
  for (std::size_t i = 1; i < main_.size(); ++i) {
    const std::uint64_t gap = sorted_[main_[i]].relocationAddress - sorted_[main_[i - 1]].relocationAddress;
    if (i == kStartupPlaces || gap >= kSmallestGap) borders_.push_back(i);
  }
  borders_.push_back(main_.size());
  startsChunk_.assign(others_.size(), 1);
  for (std::size_t i = 1; i < others_.size(); ++i) {
    startsChunk_[i] =
        sectionOf(i) != sectionOf(i - 1) ||
        sorted_[others_[i].number].relocationAddress - sorted_[others_[i - 1].number].relocationAddress > 8;
  }
}

std::vector<std::uint32_t> LinkOrderSearch::order() const {
  std::vector<std::size_t> numbers(others_.size());
  std::iota(numbers.begin(), numbers.end(), 0);
  std::ranges::stable_sort(numbers, {}, [&](std::size_t i) { return others_[i].position; });
  std::vector<std::uint32_t> result;
  result.reserve(sorted_.size());
  std::size_t next = 0;
  for (const std::size_t i : numbers) {
    while (next < others_[i].position) result.push_back(main_[next++]);
    result.push_back(others_[i].number);
  }
  result.insert(result.end(), main_.begin() + static_cast<std::ptrdiff_t>(next), main_.end());
  return result;
}

void LinkOrderSearch::arrange() {
  const auto numbers = order();
  for (std::size_t i = 0; i < numbers.size(); ++i) items_[i] = {sorted_[numbers[i]].symbolIndex, numbers[i]};
}

std::size_t LinkOrderSearch::score() {
  arrange();
  quicksort(std::span(items_), [](const Item& item) { return item.symbolIndex; });
  std::size_t right = 0;
  for (std::size_t i = 0; i < items_.size(); ++i) right += items_[i].number == i;
  return right;
}

/// Moves some neighbors to another position. Returns whether this changed anything.
bool LinkOrderSearch::moveSome(Move& move) {
  move = {};
  std::size_t middle = random(others_.size());
  // Picking a record uniformly would visit very long runs disproportionately.
  if (preferBoundaries_ && random(4) != 0) {
    for (int i = 0; i < 24 && middle && sameChunk(middle - 1, middle); ++i) middle = random(others_.size());
  }
  std::size_t begin = middle;
  std::size_t end = middle + 1;
  while (begin > 0 && sameChunk(begin - 1, middle)) --begin;
  while (end < others_.size() && sameChunk(end, middle)) ++end;
  switch (random(4)) {
    case 0:  // the second part of the chunk
      while (middle > begin && !startsChunk_[middle]) --middle;
      begin = middle;
      break;
    case 1:  // the first part
      while (middle < end && !startsChunk_[middle]) ++middle;
      end = std::max(middle, begin + 1);
      break;
    default: break;
  }
  const std::size_t position = others_[begin].position;
  const bool hasPrevious = begin > 0 && sectionOf(begin - 1) == sectionOf(begin);
  const bool hasNext = end < others_.size() && sectionOf(end) == sectionOf(begin);
  const auto borderAt = [&](std::size_t p) {
    return static_cast<std::ptrdiff_t>(std::ranges::lower_bound(borders_, p) - borders_.begin());
  };
  const std::ptrdiff_t lowest = hasPrevious ? borderAt(others_[begin - 1].position) : 0;
  const std::ptrdiff_t highest = borderAt(hasNext ? others_[end].position : main_.size());
  std::ptrdiff_t target = 0;
  switch (random(usesNeighbors_ ? 12 : 8)) {
    case 8:
    case 9:
    case 10:
    case 11: {
      // Places with the same symbol mostly keep their neighbors when they are sorted.
      const std::size_t number = others_[begin + random(end - begin)].number;
      const std::size_t distance = 1 + random(8);
      const std::size_t neighbor = random(2) == 0 ? number + distance : number - distance;
      if (neighbor >= sorted_.size() || rank_[neighbor] == kNoRank ||
          sorted_[neighbor].symbolIndex != sorted_[number].symbolIndex)
        return false;
      target =
          std::clamp(borderAt(rank_[neighbor]) - static_cast<std::ptrdiff_t>(random(2)), lowest, highest);
      break;
    }
    case 0: target = lowest; break;
    case 1: target = highest; break;
    case 2:
      target = lowest + static_cast<std::ptrdiff_t>(random(static_cast<std::size_t>(highest - lowest + 1)));
      break;
    default: {
      const auto distance = static_cast<std::ptrdiff_t>(1 + random(std::size_t{1} << random(8)));
      target = std::clamp(borderAt(position) + (random(2) == 0 ? distance : -distance), lowest, highest);
    }
  }
  const std::size_t after = borders_[static_cast<std::size_t>(target)];
  if (after == position) return false;
  move = {begin, end, position};
  for (std::size_t i = begin; i < end; ++i) others_[i].position = after;
  return true;
}

void LinkOrderSearch::undo(const Move& move) {
  for (std::size_t i = move.begin; i < move.end; ++i) others_[i].position = move.before;
}

// The ranks of all entries equal to a pivot become final at that split.
// One misplaced record can alter all later splits. First fit just the
// root partition, then its two children, and finally the full order.
std::pair<std::size_t, std::size_t> LinkOrderSearch::layerScore(unsigned depth, bool keepRoot) {
  arrange();
  const auto key = [](const Item& item) { return item.symbolIndex; };
  const auto matches = [&](std::size_t begin, std::size_t end) {
    std::size_t total = 0;
    for (std::size_t i = begin; i < end; ++i) total += items_[i].number == i;
    return total;
  };
  const auto [first, after] = partitionGroup(std::span(items_), key);
  const std::size_t root = matches(first, after);
  const auto branch = [&](std::size_t start, std::size_t end) -> std::size_t {
    if (depth == 0 || end <= start + 1) return 0;
    const auto part = std::span(items_).subspan(start, end - start);
    if (depth == 1) {
      const auto [a, b] = partitionGroup(part, key);
      return matches(start + a, start + b);
    }
    quicksort(part, key);
    return matches(start, end);
  };
  return {keepRoot ? root : 0, root + branch(0, first) + branch(after, items_.size())};
}

// In the small-data section, pointers to strings often belong to the
// source file immediately before the next string in the main section.
void LinkOrderSearch::placeSmallData(std::uint32_t smallData) {
  if (!smallData) return;
  std::map<std::uint32_t, std::map<std::uint64_t, std::size_t>> pointers;
  for (std::size_t i = 0; i < main_.size(); ++i) {
    const auto& record = sorted_[main_[i]];
    pointers[record.symbolIndex].try_emplace(record.value, i);
  }
  std::size_t previous = 0;
  for (auto& other : others_) {
    const auto& record = sorted_[other.number];
    if (record.sectionNumber != smallData) continue;
    const auto& group = pointers[record.symbolIndex];
    const auto next = group.lower_bound(record.value);
    if (next != group.end()) {
      const auto after = std::ranges::upper_bound(borders_, next->second);
      other.position = *(after - 1);  // the first border is always 0
    }
    other.position = std::max(previous, other.position);
    previous = other.position;
  }
}

void LinkOrderSearch::refine(std::vector<std::uint32_t>& guess, std::vector<std::uint32_t>& result,
                             std::size_t descents, LinkSections sections) {
  // Start from the best previous order. Put the empty relocation first
  // and the startup routine's unwind pointers after the opening records.
  // The final permutation still corrects every exception to these guesses.
  std::vector<std::size_t> before(sorted_.size());
  std::size_t position = 0;
  for (const auto number : guess) {
    before[number] = position;
    if (rank_[number] != kNoRank) ++position;
  }
  for (auto& other : others_) {
    const auto section = sorted_[other.number].sectionNumber;
    other.position = section == 0 ? 0 : section == sections.unwind ? kStartupPlaces : before[other.number];
  }
  preferBoundaries_ = true;
  // Limit the work per layer. On the second pass, prioritize the fit
  // of the root over every improvement deeper in the sort.
  const auto rounds = std::min<std::size_t>(10'000, 500'000'000 / sorted_.size());
  for (const bool keepRoot : {false, true}) {
    if (keepRoot) placeSmallData(sections.smallData);
    random_.seed(1);
    for (unsigned depth = 0; depth <= 2; ++depth) {
      auto best = layerScore(depth, keepRoot);
      std::size_t tried = 0;
      for (std::size_t step = 0; step < rounds; ++step) {
        usesNeighbors_ = random(2) != 0;
        Move move;
        for (;;) {
          if (++tried > 32 * rounds) return;
          if (!moveSome(move)) continue;
          const auto section = sectionOf(move.begin);
          if (section && section != sections.unwind) break;
          undo(move);
        }
        const auto now = layerScore(depth, keepRoot);
        if (now >= best)
          best = now;
        else
          undo(move);
      }
    }
    const auto candidate = order();
    auto exact = undoSort(sorted_, candidate);
    const auto count = countDescents(sorted_, exact);
    if (count < descents) {
      descents = count;
      guess = candidate;
      result = std::move(exact);
    }
  }
}

std::vector<std::uint32_t> LinkOrderSearch::run(std::vector<std::uint32_t>& guess, LinkSections sections) {
  // Limits of the effort. The first one is in relocations to sort.
  constexpr std::size_t kMaxWork = 4'000'000'000;
  constexpr std::size_t kMaxFailures = 150'000;  // attempts since the best result
  constexpr std::size_t kPatience = 600;         // attempts without success before a new start

  findBorders();
  guessPositions();
  std::vector<Other> start = others_;
  std::vector<Other> best = others_;
  std::size_t bestScore = score();
  // Guesses need not be entirely right, as long as undoing the sort makes them so.
  guess = order();
  std::vector<std::uint32_t> result = undoSort(sorted_, guess);
  std::size_t descents = countDescents(sorted_, result);
  std::size_t attempts = 0;
  std::size_t lastSuccess = 0;
  while (!others_.empty() && descents > 0 && attempts * sorted_.size() < kMaxWork &&
         attempts - lastSuccess < kMaxFailures) {
    // Starts over from the best result or from the first guess, with a few random changes.
    const bool fromBest = random(10) < 7;
    usesNeighbors_ = random(2) == 0;
    others_ = fromBest ? best : start;
    Move move;
    for (std::size_t kicks = fromBest ? 1 + random(3) : random(4); kicks > 0; --kicks) moveSome(move);
    std::size_t current = score();
    std::size_t chunks = 1;
    for (std::size_t i = 1; i < others_.size(); ++i) chunks += !sameChunk(i - 1, i);
    const std::size_t patience = kPatience * (1 + chunks / 8);
    ++attempts;
    for (std::size_t failures = 0; failures < patience && current < sorted_.size(); ++attempts) {
      if (!moveSome(move)) {
        ++failures;
        continue;
      }
      const std::size_t now = score();
      failures = now > current ? 0 : failures + 1;
      if (now >= current) {
        current = now;
      } else {
        undo(move);
      }
    }
    if (current <= bestScore) continue;
    bestScore = current;
    lastSuccess = attempts;
    best = others_;
    std::vector<std::uint32_t> candidate = undoSort(sorted_, order());
    if (const std::size_t count = countDescents(sorted_, candidate); count < descents) {
      guess = order();
      descents = count;
      result = std::move(candidate);
    }
  }
  // Do not spend a second search on tables with few remaining errors.
  constexpr std::size_t kMinDescents = 600;
  if (descents > kMinDescents && main_.size() >= kStartupPlaces && !others_.empty())
    refine(guess, result, descents, sections);
  return result;
}

}  // namespace

void sortLikeLinker(std::span<Relocation> relocations) {
  quicksort(relocations, [](const Relocation& relocation) { return relocation.symbolIndex; });
}

LinkOrder findLinkOrder(std::span<const Relocation> sorted, LinkSections sections) {
  if (sorted.empty()) return {};
  std::vector<std::uint32_t> guess;
  const auto exact = LinkOrderSearch(sorted).run(guess, sections);
  LinkOrder result;
  std::vector<std::uint32_t> index(sorted.size());
  result.records.reserve(sorted.size());
  for (const auto entry : guess) {
    index[entry] = static_cast<std::uint32_t>(result.records.size());
    result.records.push_back(sorted[entry]);
  }
  result.positions.reserve(sorted.size());
  for (const auto entry : exact) result.positions.push_back(index[entry]);
  return result;
}

}  // namespace silpack::mozilla
