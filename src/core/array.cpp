#include "core/array.h"

#include <cstdlib>
#include <functional>
#include <limits>

#include "core/fail.h"
#include "core/memory.h"

namespace silpack::detail {
namespace {

std::size_t bytesFor(std::size_t count, std::size_t itemSize) {
  if (count > std::numeric_limits<std::ptrdiff_t>::max() / itemSize) fail<std::length_error>("array");
  return count * itemSize;
}

}  // namespace

void* RawArray::newItems(std::size_t bytes, std::size_t alignment) {
  // allocateAligned guarantees at least 128 bytes. A larger element alignment
  // also divides the size in bytes, as required by aligned_alloc.
  if (alignment > 128) {
    if (void* items = std::aligned_alloc(alignment, bytes)) return items;
    fail<std::bad_alloc>();
  }
  if (alignment) return allocateAligned(bytes);
  void* const items = std::malloc(bytes);
  if (!items) fail<std::bad_alloc>();
  return items;
}

void RawArray::grow(std::size_t room, std::size_t itemSize, std::size_t alignment) {
  const std::size_t bytes = bytesFor(room, itemSize);
  if (alignment) {
    void* const items = newItems(bytes, alignment);
    if (size_ != 0) std::memcpy(items, items_, size_ * itemSize);
    freeItems(items_);
    items_ = items;
  } else {
    void* const items = std::realloc(items_, bytes);
    if (!items) fail<std::bad_alloc>();
    items_ = items;
  }
  room_ = room;
}

void RawArray::resizeBytes(std::size_t size, std::size_t itemSize, std::size_t alignment) {
  if (size > size_) {
    if (!items_ && !alignment) {  // The system may know of memory that is all zeros already.
      bytesFor(size, itemSize);
      items_ = std::calloc(size, itemSize);
      if (!items_) fail<std::bad_alloc>();
      room_ = size;
    } else {
      if (size > room_) grow(size_ == 0 ? size : roomFor(size - size_), itemSize, alignment);
      std::memset(static_cast<std::byte*>(items_) + size_ * itemSize, 0, (size - size_) * itemSize);
    }
  }
  size_ = size;
}

void RawArray::assignBytes(const void* items, std::size_t count, std::size_t itemSize,
                           std::size_t alignment) {
  if (count > room_) grow(count, itemSize, alignment);
  if (count != 0) std::memmove(items_, items, count * itemSize);
  size_ = count;
}

void* RawArray::insertBytes(std::size_t at, const void* items, std::size_t count, std::size_t itemSize,
                            std::size_t alignment) {
  if (count == 0) return static_cast<std::byte*>(items_) + at * itemSize;
  const auto* const base = static_cast<const std::byte*>(items_);
  const auto* source = static_cast<const std::byte*>(items);
  const std::less<const std::byte*> less;
  const bool internal = size_ && !less(source, base) && less(source, base + size_ * itemSize);
  const auto offset = internal ? static_cast<std::size_t>(source - base) : 0;
  if (count > room_ - size_) grow(roomFor(count), itemSize, alignment);

  auto* const start = static_cast<std::byte*>(items_);
  auto* const to = start + at * itemSize;
  const std::size_t bytes = count * itemSize;
  if (at != size_) std::memmove(to + bytes, to, (size_ - at) * itemSize);
  if (!internal) {
    std::memcpy(to, source, bytes);
  } else {
    // Growth can move the source. Opening the gap also moves the part
    // starting at the insertion point, even if the range straddles it.
    const auto left = offset < at * itemSize ? std::min(bytes, at * itemSize - offset) : 0;
    if (left) std::memcpy(to, start + offset, left);
    if (left < bytes) std::memcpy(to + left, start + offset + left + bytes, bytes - left);
  }
  size_ += count;
  return to;
}

void RawArray::growWith(std::size_t room, std::size_t itemSize, std::size_t alignment,
                        void (*move)(void*, void*), Destroy destroy) {
  auto* const items = static_cast<std::byte*>(newItems(bytesFor(room, itemSize), alignment));
  std::size_t done = 0;
#if defined(__cpp_exceptions)
  try {
#endif
    for (; done < size_; ++done)
      move(items + done * itemSize, static_cast<std::byte*>(items_) + done * itemSize);
#if defined(__cpp_exceptions)
  } catch (...) {
    while (done) destroy(items + --done * itemSize);
    freeItems(items);
    throw;
  }
#endif
  destroyWith(0, itemSize, destroy);
  freeItems(items_);
  items_ = items;
  room_ = room;
}

// The caller materializes the new item before growth in case it refers to an old item.
// Commit the new size only after the final construction succeeds.
[[gnu::noinline]] void* RawArray::growAndAppend(void* value, std::size_t itemSize, std::size_t alignment,
                                                void (*move)(void*, void*), Destroy destroy) {
  growWith(roomFor(1), itemSize, alignment, move, destroy);
  void* const added = static_cast<std::byte*>(items_) + size_ * itemSize;
  move(added, value);
  ++size_;
  return added;
}

void RawArray::destroyWith(std::size_t from, std::size_t itemSize, void (*destroy)(void*)) {
  for (std::size_t i = from; i < size_; ++i) destroy(static_cast<std::byte*>(items_) + i * itemSize);
}

void RawArray::eraseBytes(std::size_t begin, std::size_t end, std::size_t itemSize) {
  if (begin == end) return;
  std::byte* const items = static_cast<std::byte*>(items_);
  if (end != size_) std::memmove(items + begin * itemSize, items + end * itemSize, (size_ - end) * itemSize);
  size_ -= end - begin;
}

}  // namespace silpack::detail
