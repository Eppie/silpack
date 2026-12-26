#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace silpack::ooffice {

// The places at some base address that have been accessed: the variables and arguments of the
// current function on the stack, or the fields of an object.
class AccessedPlaces {
 public:
  struct Place {
    std::int32_t offset = 0;         // from the base, which is the return address for the stack
    std::uint64_t lastAccess = 0;    // the form of the instruction
    std::uint64_t accessBefore = 0;  // the form of the one before that
    std::int32_t cameAfter = 0;      // the one accessed before it the last time
    std::uint32_t accesses = 0;
    std::uint32_t accessedAt = 0;  // in instructions
  };

  void clear() { places_.clear(); }

  void access(std::int32_t offset, std::uint64_t form, std::uint32_t now) {
    Place place{.offset = offset};
    const auto found =
        std::find_if(places_.begin(), places_.end(), [&](const Place& p) { return p.offset == offset; });
    if (found != places_.end()) place = *found;
    place.accessBefore = place.lastAccess;
    place.lastAccess = form;
    place.cameAfter = last(1);
    ++place.accesses;
    place.accessedAt = now;
    if (found != places_.end()) places_.erase(found);
    if (places_.size() == kMaxPlaces) places_.erase(places_.begin());
    places_.push_back(place);
  }

  /// Least recently accessed first.
  const std::vector<Place>& all() const { return places_; }
  bool contains(std::int32_t offset) const {
    return std::any_of(places_.begin(), places_.end(), [&](const Place& p) { return p.offset == offset; });
  }
  /// The offset of a recently accessed place, all of them different: 1 is the latest.
  std::int32_t last(std::size_t age) const {
    return age <= places_.size() ? places_[places_.size() - age].offset : kNone;
  }
  static constexpr std::int32_t kNone = 1;

 private:
  static constexpr std::size_t kMaxPlaces = 48;
  std::vector<Place> places_;
};

}  // namespace silpack::ooffice
