#include "suite.h"

#include <algorithm>
#include <cstdint>
#include <memory>
#include <stdexcept>

#include "core/array.h"
#include "core/callback.h"
#include "core/map.h"
#include "core/memory.h"
#include "core/sort.h"

namespace tests {
namespace {

using silpack::Array;

bool inserts() {
  for (const bool reserve : {false, true}) {
    Array<int> items{1, 2, 3, 4};
    if (reserve) items.reserve(16);
    items.insert(items.begin() + 2, items.begin() + 1, items.end());
    if (items != Array<int>{1, 2, 2, 3, 4, 3, 4}) return false;
    items.assign(items.begin() + 2, items.begin() + 5);
    if (items != Array<int>{2, 3, 4}) return false;
  }
  return true;
}

bool owners() {
  Array<Array<std::unique_ptr<int>>> rows;
  for (int i = 0; i < 40; ++i) rows.emplace_back().push_back(std::make_unique<int>(i));
  rows.erase(rows.begin() + 1, rows.begin() + 39);
  if (rows.size() != 2 || *rows.front().front() != 0 || *rows.back().front() != 39) return false;
  silpack::AlignedVector<float> floats(16);
  floats.resize(1024);
  if (reinterpret_cast<std::uintptr_t>(floats.data()) % silpack::kCacheLine) return false;
  try {
    floats.reserve(floats.max_size() + 1);
  } catch (const std::length_error&) {
    return floats.size() == 1024 && floats.back() == 0;
  }
  return false;
}

bool failedGrowth() {
  struct Failure {};
  struct Item {
    int& live;
    int& copies;
    Item(int& liveCount, int& remaining) : live(liveCount), copies(remaining) { ++live; }
    Item(const Item& other) : live(other.live), copies(other.copies) {
      if (!copies--) throw Failure{};
      ++live;
    }
    ~Item() { --live; }
  };

  // Force a failure both while relocating an existing item and while adding
  // its successor. Either way the two original items must still be usable.
  for (int copies : {1, 2}) {
    int live = 0;
    {
      Array<Item> items;
      items.reserve(2);
      items.emplace_back(live, copies);
      items.emplace_back(live, copies);
      try {
        items.emplace_back(live, copies);
        return false;
      } catch (const Failure&) {
        if (items.size() != 2 || live != 2) return false;
      }
      copies = 5;
      items.push_back(items.front());
      if (live != 3 || items.size() != 3) return false;
    }
    if (live != 0) return false;
  }
  return true;
}

bool callbacks() {
  silpack::Callback<int> copy;
  int value = 5;
  {
    const silpack::Callback<int> original = [offset = 7, &value] { return value + offset; };
    copy = original;
  }
  ++value;
  if (copy() != 13) return false;
  int (*missing)() = nullptr;
  try {
    silpack::Callback<int> empty = missing;
    empty();
  } catch (const std::bad_function_call&) {
    return true;
  }
  return false;
}

bool borrowedCallbacks() {
  const auto add = [bias = std::make_unique<int>(7)](int i) { return *bias + i; };
  const silpack::FunctionRef<int(int)> ref = add;
  const auto copy = ref;
  const silpack::FunctionRef<int(int)> empty;
  if (empty || !copy || copy(3) != 10) return false;
  int (*pointer)(int) = [](int i) { return i * 2; };
  const silpack::FunctionRef<int(int)> byValue = pointer;
  pointer = nullptr;
  const silpack::FunctionRef<int(int)> missing = pointer;
  if (missing || !byValue || byValue(6) != 12) return false;
  try {
    empty(0);
  } catch (const std::bad_function_call&) {
    return true;
  }
  return false;
}

bool stableOrder() {
  struct Entry {
    int key;
    int position;
    bool operator==(const Entry&) const = default;
  };
  for (int n : {0, 1, 11, 12, 13, 24, 25, 97, 256}) {
    Array<Entry> rows;
    for (int i = 0; i < n; ++i) rows.push_back({(i * 17) % 9, i});
    auto expected = rows;
    std::ranges::stable_sort(expected, {}, &Entry::key);
    silpack::stableSort(rows, {}, &Entry::key);
    if (rows != expected) return false;
  }
  return true;
}

bool hashTables() {
  silpack::HashMap<unsigned, int> numbers;
  int* first = &numbers[0];
  *first = 13;
  for (unsigned i = 1; i <= 1000; ++i) numbers.try_emplace(i, static_cast<int>(i * 2));
  if (first != &numbers.at(0) || *first != 13) return false;
  auto copy = numbers;
  for (unsigned i = 0; i <= 1000; i += 2) copy.erase(i);
  for (unsigned i = 1; i < 1000; i += 2) {
    if (copy.contains(i - 1) || copy.at(i) != static_cast<int>(i * 2)) return false;
  }
  silpack::HashSet<unsigned> seen;
  copy.forEach([&](const auto& item) { seen.insert(item.first); });
  return seen.size() == 500 && numbers.size() == 1001 && !seen.insert(1).second;
}

}  // namespace

void testContainers(Suite& suite) {
  suite.check(borrowedCallbacks(), "borrowing a noncopyable callback");
  suite.check(callbacks(), "owning a small callback and copying its captures");
  suite.check(stableOrder(), "stable sort preserves ties across incomplete runs");
  suite.check(hashTables(), "hash growth, pointer stability, copying and removal");
  suite.check(inserts(), "overlapping array inserts and assignment");
  suite.check(failedGrowth(), "array growth rolls back on failed element construction");
  suite.check(owners(), "array ownership, alignment and size limits");
}

}  // namespace tests
