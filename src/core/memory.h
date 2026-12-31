#pragma once

#include <cstddef>
#include <memory>
#include <vector>

namespace silpack {

// The models spend much of their time waiting for memory. Two things make the waits shorter:
// data that begins where a cache line begins, and large pages for large tables, so that the
// processor finds a page's address more often without looking it up.

/// How much a processor loads at once. Prefetching has to ask for each line.
#if defined(__APPLE__) && defined(__aarch64__)
inline constexpr std::size_t kCacheLine = 128;
#else
inline constexpr std::size_t kCacheLine = 64;
#endif

namespace detail {
void* allocateAligned(std::size_t bytes);
void freeAligned(void* memory);
/// `block` is what must be freed.
void* allocateZeros(std::size_t bytes, void*& block);
}  // namespace detail

template <typename T>
struct AlignedAllocator {
  using value_type = T;

  AlignedAllocator() = default;
  template <typename Other>
  AlignedAllocator(const AlignedAllocator<Other>&) {}
  T* allocate(std::size_t count) { return static_cast<T*>(detail::allocateAligned(count * sizeof(T))); }
  void deallocate(T* memory, std::size_t) { detail::freeAligned(memory); }
  template <typename Other>
  bool operator==(const AlignedAllocator<Other>&) const {
    return true;
  }
};

/// For large tables, and for what Float32x16 loads.
template <typename T>
using AlignedVector = std::vector<T, AlignedAllocator<T>>;

struct FreeZeros {
  void* block = nullptr;
  void operator()(void*) const { detail::freeAligned(block); }
};

/// An array whose bytes are all zeros. Nothing constructs or destroys the items. The system only
/// provides memory for the parts that get used.
template <typename T>
using ZeroedArray = std::unique_ptr<T[], FreeZeros>;

template <typename T>
ZeroedArray<T> makeZeroed(std::size_t count) {
  void* block = nullptr;
  auto* const items = static_cast<T*>(detail::allocateZeros(count * sizeof(T), block));
  return ZeroedArray<T>(items, FreeZeros{block});
}

}  // namespace silpack
