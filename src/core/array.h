#pragma once

#include <algorithm>
#include <compare>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include <iterator>
#include <limits>
#include <memory>
#include <new>
#include <stdexcept>
#include <type_traits>
#include <utility>

#if defined(__clang__) || defined(__GNUC__)
// Items may convert what they are made from, as in the standard library.
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wconversion"
#pragma GCC diagnostic ignored "-Wsign-conversion"
#endif

#include "core/fail.h"

namespace silpack {
namespace detail {

// What an Array does with items that are just bytes. All types share this code.
class RawArray {
 protected:
  RawArray() = default;
  void grow(std::size_t room, std::size_t itemSize, std::size_t alignment);
  /// Appends zeros, or takes items away.
  void resizeBytes(std::size_t size, std::size_t itemSize, std::size_t alignment);
  /// Replaces everything.
  void assignBytes(const void* items, std::size_t count, std::size_t itemSize, std::size_t alignment);
  /// Inserts items before `at`, which may be the end. Returns where they are.
  void* insertBytes(std::size_t at, const void* items, std::size_t count, std::size_t itemSize,
                    std::size_t alignment);
  using Destroy = void (*)(void*) noexcept;
  void growWith(std::size_t room, std::size_t itemSize, std::size_t alignment, void (*move)(void*, void*),
                Destroy destroy);
  void* growAndAppend(void* value, std::size_t itemSize, std::size_t alignment, void (*move)(void*, void*),
                      Destroy destroy);
  void destroyWith(std::size_t from, std::size_t itemSize, void (*destroy)(void* item));
  void eraseBytes(std::size_t begin, std::size_t end, std::size_t itemSize);
  static void* newItems(std::size_t bytes, std::size_t alignment);
  static void freeItems(void* items) { std::free(items); }
  /// Room for one more item, which now counts as part of the array.
  void* addItem(std::size_t itemSize) {
    if (size_ == room_) grow(roomFor(1), itemSize, 0);
    return static_cast<std::byte*>(items_) + size_++ * itemSize;
  }
  std::size_t roomFor(std::size_t more) const {
    if (more > static_cast<std::size_t>(std::numeric_limits<std::ptrdiff_t>::max()) - size_)
      fail<std::length_error>("array");
    return std::max(size_ + more, 2 * room_);
  }

  void* items_ = nullptr;
  std::size_t size_ = 0;
  std::size_t room_ = 0;
};

}  // namespace detail

template <typename T, bool kIsAligned = false>
class Array;

// Share allocation and byte operations between element types. Owners and other
// nontrivial elements move through their constructors.
template <typename T, bool kIsAligned>
class Array : private detail::RawArray {
 public:
  using value_type = T;
  using size_type = std::size_t;
  using difference_type = std::ptrdiff_t;
  using reference = T&;
  using const_reference = const T&;
  using pointer = T*;
  using const_pointer = const T*;
  using iterator = T*;
  using const_iterator = const T*;
  using reverse_iterator = std::reverse_iterator<T*>;
  using const_reverse_iterator = std::reverse_iterator<const T*>;

  Array() = default;
  explicit Array(std::size_t size) : Array() { resize(size); }
  Array(std::size_t size, const T& value) : Array() { append(size, value); }
  Array(std::initializer_list<T> items) : Array() { append(items.begin(), items.end()); }
  template <std::input_iterator Iterator>
  Array(Iterator begin, Iterator end) : Array() {
    append(begin, end);
  }
  Array(const Array& other) : Array() { append(other.begin(), other.end()); }
  Array(Array&& other) noexcept { swap(other); }
  ~Array() { release(); }

  Array& operator=(const Array& other) {
    if (this != &other) assign(other.begin(), other.end());
    return *this;
  }
  Array& operator=(Array&& other) noexcept {
    if (this != &other) {
      release();
      items_ = std::exchange(other.items_, nullptr);
      size_ = std::exchange(other.size_, 0);
      room_ = std::exchange(other.room_, 0);
    }
    return *this;
  }
  Array& operator=(std::initializer_list<T> items) {
    assign(items.begin(), items.end());
    return *this;
  }

  T* data() { return static_cast<T*>(items_); }
  const T* data() const { return static_cast<const T*>(items_); }
  T* begin() { return data(); }
  const T* begin() const { return data(); }
  T* end() { return data() + size_; }
  const T* end() const { return data() + size_; }
  const T* cbegin() const { return begin(); }
  const T* cend() const { return end(); }
  reverse_iterator rbegin() { return reverse_iterator(end()); }
  const_reverse_iterator rbegin() const { return const_reverse_iterator(end()); }
  reverse_iterator rend() { return reverse_iterator(begin()); }
  const_reverse_iterator rend() const { return const_reverse_iterator(begin()); }

  std::size_t size() const { return size_; }
  static constexpr std::size_t max_size() noexcept {
    return static_cast<std::size_t>(std::numeric_limits<std::ptrdiff_t>::max()) / sizeof(T);
  }
  std::size_t capacity() const { return room_; }
  bool empty() const { return size_ == 0; }
  T& operator[](std::size_t i) { return data()[i]; }
  const T& operator[](std::size_t i) const { return data()[i]; }
  T& at(std::size_t i) {
    if (i >= size_) fail<std::out_of_range>("array");
    return data()[i];
  }
  const T& at(std::size_t i) const { return const_cast<Array*>(this)->at(i); }
  T& front() { return data()[0]; }
  const T& front() const { return data()[0]; }
  T& back() { return data()[size_ - 1]; }
  const T& back() const { return data()[size_ - 1]; }

  void reserve(std::size_t size) {
    if (size > room_) makeRoom(size);
  }
  void clear() { truncate(0); }
  void resize(std::size_t size) {
    if (size == size_) return;
    if constexpr (isZeroed()) {
      resizeBytes(size, sizeof(T), alignment());
    } else {
      if (size <= size_) return truncate(size);
      reserve(size);
      // Let the compiler combine repeated initializers for large model tables.
      std::uninitialized_value_construct_n(end(), size - size_);
      size_ = size;
    }
  }
  void resize(std::size_t size, const T& value) {
    if (size <= size_)
      truncate(size);
    else
      append(size - size_, value);
  }

  void push_back(const T& value) { emplace_back(value); }
  void push_back(T&& value) { emplace_back(std::move(value)); }
  template <typename... Arguments>
  T& emplace_back(Arguments&&... arguments) {
    if constexpr (isPlain() && !alignment() && std::is_nothrow_move_constructible_v<T>) {
      // The value comes first, because it may depend on an item that is about to move.
      T value = make(std::forward<Arguments>(arguments)...);
      return *::new (addItem(sizeof(T))) T(std::move(value));
    }
    if (size_ == room_) return addWithGrowth(make(std::forward<Arguments>(arguments)...));
    T* const added = construct(end(), std::forward<Arguments>(arguments)...);
    ++size_;
    return *added;
  }
  void pop_back() { truncate(size_ - 1); }

  void assign(std::size_t size, const T& value) {
    if constexpr (isPlain()) {
      const T copy = value;
      reserve(size);
      std::uninitialized_fill_n(data(), size, copy);
      size_ = size;
    } else {
      Array(size, value).swap(*this);
    }
  }
  void assign(std::initializer_list<T> items) { assign(items.begin(), items.end()); }
  template <std::input_iterator Iterator>
  void assign(Iterator begin, Iterator end) {
    if constexpr (isCopiable<Iterator>()) {
      assignBytes(addressOf(begin, end), static_cast<std::size_t>(end - begin), sizeof(T), alignment());
    } else {
      Array(begin, end).swap(*this);
    }
  }

  T* insert(const T* at, const T& value) { return insertOne(at, T(value)); }
  T* insert(const T* at, T&& value) { return insertOne(at, std::move(value)); }
  T* insert(const T* at, std::size_t count, const T& value) {
    const std::size_t index = static_cast<std::size_t>(at - begin()), before = size_;
    append(count, value);
    std::rotate(begin() + index, begin() + before, end());
    return begin() + index;
  }
  T* insert(const T* at, std::initializer_list<T> items) { return insert(at, items.begin(), items.end()); }
  template <std::input_iterator Iterator>
  T* insert(const T* at, Iterator first, Iterator last) {
    const std::size_t index = static_cast<std::size_t>(at - begin());
    if constexpr (isCopiable<Iterator>()) {
      return static_cast<T*>(insertBytes(index, addressOf(first, last),
                                         static_cast<std::size_t>(last - first), sizeof(T), alignment()));
    } else {
      const std::size_t before = size_;
      // The source can be part of this array, even through an iterator adaptor.
      Array copy(first, last);
      if (copy.size() > room_ - size_) makeRoom(roomFor(copy.size()));
      for (auto& item : copy) emplace_back(std::move_if_noexcept(item));
      if (index != before) std::rotate(begin() + index, begin() + before, end());
      return begin() + index;
    }
  }
  template <typename... Arguments>
  T* emplace(const T* at, Arguments&&... arguments) {
    return insertOne(at, make(std::forward<Arguments>(arguments)...));
  }

  T* erase(const T* at) { return erase(at, at + 1); }
  T* erase(const T* first, const T* last) {
    T* const from = begin() + (first - begin());
    if constexpr (isPlain()) {
      eraseBytes(static_cast<std::size_t>(first - begin()), static_cast<std::size_t>(last - begin()),
                 sizeof(T));
    } else if (first != last) {
      truncate(static_cast<std::size_t>(std::move(begin() + (last - begin()), end(), from) - begin()));
    }
    return from;
  }

  void swap(Array& other) noexcept {
    std::swap(items_, other.items_);
    std::swap(size_, other.size_);
    std::swap(room_, other.room_);
  }
  friend void swap(Array& a, Array& b) noexcept { a.swap(b); }

  friend bool operator==(const Array& a, const Array& b) {
    return std::equal(a.begin(), a.end(), b.begin(), b.end());
  }
  friend auto operator<=>(const Array& a, const Array& b)
    requires std::three_way_comparable<T>
  {
    return std::lexicographical_compare_three_way(a.begin(), a.end(), b.begin(), b.end());
  }

 private:
  static constexpr std::size_t alignment() {
    return kIsAligned || alignof(T) > alignof(std::max_align_t) ? alignof(T) : 0;
  }
  static constexpr bool isZeroed() {
    return std::is_trivially_copyable_v<T> && std::is_trivially_default_constructible_v<T> &&
           !std::is_member_pointer_v<T>;
  }
  static constexpr bool isPlain() {
    return std::is_trivially_copy_constructible_v<T> && std::is_trivially_copyable_v<T>;
  }
  template <typename Iterator>
  static constexpr bool isCopiable() {
    return isPlain() && std::contiguous_iterator<Iterator> && std::is_same_v<std::iter_value_t<Iterator>, T>;
  }
  template <typename Iterator>
  static const void* addressOf(Iterator begin, Iterator end) {
    return begin == end ? nullptr : std::to_address(begin);
  }

  template <typename... Arguments>
  static T* construct(T* at, Arguments&&... arguments) {
    if constexpr (std::is_arithmetic_v<T>)
      return ::new (static_cast<void*>(at)) T(static_cast<T>(arguments)...);
    else if constexpr (std::is_constructible_v<T, Arguments...>)
      return ::new (static_cast<void*>(at)) T(std::forward<Arguments>(arguments)...);
    else
      return ::new (static_cast<void*>(at)) T{std::forward<Arguments>(arguments)...};
  }
  template <typename... Arguments>
  static T make(Arguments&&... arguments) {
    if constexpr (std::is_arithmetic_v<T>)
      return T(static_cast<T>(arguments)...);
    else if constexpr (std::is_constructible_v<T, Arguments...>)
      return T(std::forward<Arguments>(arguments)...);
    else
      return T{std::forward<Arguments>(arguments)...};
  }

  static void destroyItem(void* item) noexcept { static_cast<T*>(item)->~T(); }
  static void moveItem(void* to, void* from) { ::new (to) T(std::move_if_noexcept(*static_cast<T*>(from))); }
  void makeRoom(std::size_t room) {
    if constexpr (std::is_trivially_copyable_v<T>)
      grow(room, sizeof(T), alignment());
    else
      growWith(room, sizeof(T), alignment(), moveItem, destroyItem);
  }
  [[gnu::noinline]] T& addWithGrowth(T value) {
    if constexpr (std::is_trivially_copyable_v<T>) {
      makeRoom(roomFor(1));
      T* const added = ::new (static_cast<void*>(end())) T(std::move_if_noexcept(value));
      ++size_;
      return *added;
    } else {
      return *static_cast<T*>(
          growAndAppend(std::addressof(value), sizeof(T), alignment(), moveItem, destroyItem));
    }
  }
  T* insertOne(const T* at, T value) {
    const std::size_t index = static_cast<std::size_t>(at - begin());
    if constexpr (isPlain()) return static_cast<T*>(insertBytes(index, &value, 1, sizeof(T), alignment()));
    emplace_back(std::move(value));
    std::rotate(begin() + index, end() - 1, end());
    return begin() + index;
  }
  [[gnu::noinline]] void append(std::size_t count, const T& value) {
    if (count == 0) return;
    const T copy = value;
    if (count > room_ - size_) makeRoom(size_ == 0 ? count : roomFor(count));
    std::uninitialized_fill_n(end(), count, copy);
    size_ += count;
  }
  template <typename Iterator>
  void append(Iterator first, Iterator last) {
    if constexpr (isCopiable<Iterator>()) {
      insertBytes(size_, addressOf(first, last), static_cast<std::size_t>(last - first), sizeof(T),
                  alignment());
    } else {
      if constexpr (std::forward_iterator<Iterator>) {
        const auto count = static_cast<std::size_t>(std::distance(first, last));
        if (count > room_ - size_) makeRoom(size_ == 0 ? count : roomFor(count));
      }
      for (; first != last; ++first) emplace_back(*first);
    }
  }
  void truncate(std::size_t size) {
    if constexpr (!std::is_trivially_destructible_v<T>) destroyFrom(size);
    size_ = size;
  }
  void destroyFrom(std::size_t size) { destroyWith(size, sizeof(T), destroyItem); }
  void release() {
    if constexpr (!std::is_trivially_destructible_v<T>) destroyFrom(0);
    freeItems(items_);
  }
};

template <typename T>
Array(std::size_t, const T&) -> Array<T>;
template <std::input_iterator Iterator>
Array(Iterator, Iterator) -> Array<std::iter_value_t<Iterator>>;

/// Returns how many items it took out.
template <typename T, bool kIsAligned, typename Condition>
std::size_t eraseIf(Array<T, kIsAligned>& items, Condition condition) {
  const auto rest = std::remove_if(items.begin(), items.end(), condition);
  const auto count = static_cast<std::size_t>(items.end() - rest);
  items.erase(rest, items.end());
  return count;
}

}  // namespace silpack

#if defined(__clang__) || defined(__GNUC__)
#pragma GCC diagnostic pop
#endif
