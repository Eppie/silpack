#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <stdexcept>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <utility>

#include "core/array.h"
#include "core/fail.h"
#include "core/hash.h"

namespace silpack {
namespace detail {

// Each node stays at a fixed address. Only the table of pointers moves on growth.
// The first free place at or after the initial hash holds the node.
class RawMap {
 protected:
  struct Entry {
    std::uint64_t code;
  };
  using IsSame = bool (*)(const Entry* node, const void* key);

  RawMap() = default;
  RawMap(const RawMap&) = delete;
  Entry* findNode(std::uint64_t code, const void* key, IsSame isSame) const;
  void makeRoom();
  void put(Entry* node) noexcept;
  void remove(const Entry* node);
  void takeFrom(RawMap& other);

  Array<Entry*> places_;
  std::size_t size_ = 0;
};

// What a map and a set have in common. `Item` is what a node holds, and `KeyOf` gets the key from it.
template <typename Key, typename Item, typename KeyOf>
class HashTable : protected RawMap {
 public:
  HashTable() = default;
  HashTable(const HashTable& other) : HashTable() {
    // Delegation runs clear() on partial copies if an item throws.
    places_.resize(other.places_.size());
    for (std::size_t i = 0; i < places_.size(); ++i) {
      if (other.places_[i]) places_[i] = new Node(*static_cast<const Node*>(other.places_[i]));
    }
    size_ = other.size_;
  }
  HashTable(HashTable&& other) noexcept { takeFrom(other); }
  HashTable& operator=(const HashTable& other) {
    if (this != &other) *this = HashTable(other);
    return *this;
  }
  HashTable& operator=(HashTable&& other) noexcept {
    if (this != &other) {
      clear();
      takeFrom(other);
    }
    return *this;
  }
  ~HashTable() { clear(); }

  std::size_t size() const { return size_; }
  bool empty() const { return size_ == 0; }
  /// The item, or end(). It stays in the same place until it is erased.
  Item* find(const Key& key) { return itemOf(lookup(key)); }
  const Item* find(const Key& key) const { return itemOf(lookup(key)); }
  Item* end() { return nullptr; }
  const Item* end() const { return nullptr; }
  bool contains(const Key& key) const { return find(key) != end(); }
  std::size_t count(const Key& key) const { return contains(key); }

  /// Calls visit(item) for each. The order means nothing, so the result must not depend on it.
  template <typename Visit>
  void forEach(Visit visit) {
    for (Entry* const node : places_) {
      if (node) visit(static_cast<Node*>(node)->item);
    }
  }
  template <typename Visit>
  void forEach(Visit visit) const {
    for (const Entry* const node : places_) {
      if (node) visit(static_cast<const Node*>(node)->item);
    }
  }

  void erase(const Item* item) { erase(KeyOf()(*item)); }
  std::size_t erase(const Key& key) {
    Node* const node = lookup(key);
    if (!node) return 0;
    remove(node);
    delete node;
    return 1;
  }
  [[gnu::noinline]] void clear() {
    for (Entry* const node : places_) delete static_cast<Node*>(node);
    places_.clear();
    size_ = 0;
  }

 protected:
  struct Node : Entry {
    Item item;
  };

  template <typename... Arguments>
  Item* create(const Key& key, Arguments&&... arguments) {
    makeRoom();
    Node* const node = new Node{{codeOf(key)}, Item(std::forward<Arguments>(arguments)...)};
    put(node);
    ++size_;
    return &node->item;
  }

 private:
  static constexpr bool kIsNumber = std::is_integral_v<Key> || std::is_enum_v<Key> || std::is_pointer_v<Key>;

  // Compare numbers by their entire value. Text codes only filter candidates.
  static std::uint64_t codeOf(const Key& key) {
    if constexpr (kIsNumber) {
      static_assert(sizeof(Key) <= sizeof(std::uint64_t));
      if constexpr (std::is_pointer_v<Key>)
        return reinterpret_cast<std::uintptr_t>(key);
      else
        return static_cast<std::uint64_t>(key);
    } else {
      return hashText(std::string_view(key));
    }
  }
  static bool hasKey(const Entry* node, const void* key) {
    return KeyOf()(static_cast<const Node*>(node)->item) == *static_cast<const Key*>(key);
  }
  Node* lookup(const Key& key) const {
    return static_cast<Node*>(findNode(codeOf(key), &key, kIsNumber ? nullptr : &hasKey));
  }
  static Item* itemOf(Node* node) { return node ? &node->item : nullptr; }
};

struct FirstOf {
  template <typename Pair>
  const auto& operator()(const Pair& pair) const {
    return pair.first;
  }
};

}  // namespace detail

// Like std::unordered_map, but with less code for each type. Its items stay in the same place. Only
// forEach() goes through them all.
template <typename Key, typename Value>
class HashMap : public detail::HashTable<Key, std::pair<const Key, Value>, detail::FirstOf> {
 public:
  using Item = std::pair<const Key, Value>;

  Value& operator[](const Key& key) { return try_emplace(key).first->second; }
  Value& at(const Key& key) {
    Item* const item = this->find(key);
    if (!item) fail<std::out_of_range>("map");
    return item->second;
  }
  const Value& at(const Key& key) const { return const_cast<HashMap*>(this)->at(key); }
  /// Returns the item with the key, and whether it is new.
  template <typename... Arguments>
  std::pair<Item*, bool> try_emplace(const Key& key, Arguments&&... arguments) {
    if (Item* const item = this->find(key)) return {item, false};
    return {this->create(key, std::piecewise_construct, std::forward_as_tuple(key),
                         std::forward_as_tuple(std::forward<Arguments>(arguments)...)),
            true};
  }
  template <typename New>
  std::pair<Item*, bool> emplace(const Key& key, New&& value) {
    return try_emplace(key, std::forward<New>(value));
  }
  std::pair<Item*, bool> insert(const Item& item) { return try_emplace(item.first, item.second); }
  template <typename New>
  void insert_or_assign(const Key& key, New&& value) {
    const auto [item, inserted] = try_emplace(key, std::forward<New>(value));
    if (!inserted) item->second = std::forward<New>(value);
  }
};

/// Like std::unordered_set, with the same differences.
template <typename Key>
class HashSet : public detail::HashTable<Key, const Key, std::identity> {
 public:
  std::pair<const Key*, bool> insert(const Key& key) {
    if (const Key* const item = this->find(key)) return {item, false};
    return {this->create(key, key), true};
  }
};

}  // namespace silpack
