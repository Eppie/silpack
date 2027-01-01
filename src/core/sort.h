#pragma once

#include <algorithm>
#include <cstddef>
#include <functional>
#include <utility>

#include "core/array.h"

namespace silpack {

// Insert each item after earlier items of equal rank. Small lists need no scratch space.
template <typename T, typename Less>
void insertionSort(T* items, std::size_t count, Less less) {
  for (std::size_t i = 1; i < count; ++i) {
    if (!less(items[i], items[i - 1])) continue;
    T item = std::move(items[i]);
    auto j = i;
    do {
      items[j] = std::move(items[j - 1]);
      --j;
    } while (j && less(item, items[j - 1]));
    items[j] = std::move(item);
  }
}

// Sort short runs directly. Merge neighboring runs into one reusable buffer,
// taking from the left first on ties. May invalidate pointers into the array.
template <typename T, typename Less = std::less<>, typename Projection = std::identity>
void stableSort(Array<T>& items, Less less = {}, Projection projection = {}) {
  const auto before = [&](const T& a, const T& b) {
    return std::invoke(less, std::invoke(projection, a), std::invoke(projection, b));
  };
  constexpr std::size_t kRun = 12;
  const auto n = items.size();
  if (n < 2) return;
  for (std::size_t i = 0; i < n; i += kRun) insertionSort(items.data() + i, std::min(kRun, n - i), before);
  if (n <= kRun) return;
  Array<T> merged(n);
  for (std::size_t width = kRun; width < n; width *= 2) {
    for (std::size_t first = 0; first < n; first += 2 * width) {
      const std::size_t middle = std::min(first + width, n), end = std::min(middle + width, n);
      std::size_t left = first, right = middle;
      for (std::size_t to = first; to < end; ++to) {
        const bool takeRight = left == middle || (right < end && before(items[right], items[left]));
        merged[to] = std::move(items[takeRight ? right++ : left++]);
      }
    }
    items.swap(merged);
  }
}

}  // namespace silpack
