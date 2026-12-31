#include "core/map.h"

#include <algorithm>
#include <utility>

namespace silpack::detail {

RawMap::Entry* RawMap::findNode(std::uint64_t code, const void* key, IsSame isSame) const {
  if (places_.empty()) return nullptr;
  const std::size_t mask = places_.size() - 1;
  for (std::size_t i = hashOf({code}) & mask; places_[i]; i = (i + 1) & mask) {
    Entry* const node = places_[i];
    if (node->code == code && (!isSame || isSame(node, key))) return node;
  }
  return nullptr;
}

void RawMap::put(Entry* node) noexcept {
  const std::size_t mask = places_.size() - 1;
  std::size_t i = hashOf({node->code}) & mask;
  while (places_[i]) i = (i + 1) & mask;
  places_[i] = node;
}

void RawMap::makeRoom() {
  // At least half the places stay free. Allocate before changing the live table.
  if (size_ < places_.size() / 2) return;
  Array<Entry*> before(std::max<std::size_t>(8, 2 * places_.size()));
  places_.swap(before);
  for (Entry* const old : before) {
    if (old) put(old);
  }
}

void RawMap::remove(const Entry* node) {
  const std::size_t mask = places_.size() - 1;
  std::size_t i = hashOf({node->code}) & mask;
  while (places_[i] != node) i = (i + 1) & mask;
  places_[i] = nullptr;
  --size_;
  // Those behind it may have wanted its place.
  for (i = (i + 1) & mask; places_[i]; i = (i + 1) & mask) put(std::exchange(places_[i], nullptr));
}

void RawMap::takeFrom(RawMap& other) {
  places_ = std::move(other.places_);
  size_ = std::exchange(other.size_, 0);
}

}  // namespace silpack::detail
