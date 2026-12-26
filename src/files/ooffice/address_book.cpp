#include "files/ooffice/address_book.h"

#include <algorithm>
#include <iterator>
#include <utility>

#include "core/hash.h"

namespace silpack::ooffice {
namespace {

constexpr std::int32_t kStepsAhead = 6;
constexpr std::int32_t kStepsBack = 2;
constexpr std::uint32_t kFarthest = 4096;

}  // namespace

AddressBook::AddressBook(const PeImage& layout, ByteView outline) : layout_(layout), outline_(outline) {
  const auto add = [&](std::uint32_t start, std::uint32_t end, bool isStored) {
    if (start >= end) return;
    Region region{.start = start, .end = end, .isStored = isStored, .last = start};
    for (std::uint32_t at = start; at + 4 <= end; at += 4) {
      if (startsSomething(region, at)) region.things.push_back(at);
    }
    regions_.push_back(std::move(region));
  };
  for (std::size_t i = 0; i < layout.sections.size(); ++i) {
    const PeImage::Section& section = layout.sections[i];
    if (section.isCode || section.address != section.start) continue;
    const std::uint32_t imports = std::clamp(layout.importsEnd, section.start, section.end);
    if (layout.importsStart == section.start) add(section.start, imports, true);
    // The zeros at the end of the section belong to what is not stored.
    std::uint32_t end = section.end;
    while (end > section.start && outline[end - 1] == 0) --end;
    end = std::min((end + 3) / 4 * 4, section.end);
    add(layout.importsStart == section.start ? imports : section.start, end, true);
    add(end, i + 1 < layout.sections.size() ? layout.sections[i + 1].address : layout.size, false);
  }
}

bool AddressBook::startsSomething(const Region& region, std::uint32_t address) const {
  if (!region.isStored || region.end == layout_.importsEnd) return true;
  return address == region.start || (outline_[address - 1] == 0 && readWord(outline_, address) != 0) ||
         layout_.isAddress(readWord(outline_, address - 4));
}

void AddressBook::addAround(std::uint32_t number, std::uint32_t last, bool isSameKind) {
  const Region& region = regions_[number];
  const auto add = [&](std::uint32_t address, std::int32_t step) {
    const bool isKnown = std::any_of(next_.begin(), next_.end(),
                                     [&](const Entry& e) { return e.address == address + layout_.base; });
    if (isKnown) return;
    next_.push_back({.address = address + layout_.base,
                     .region = number * 2 + isSameKind,
                     .step = step,
                     .distance = address - last,
                     .content = region.isStored ? readWord(outline_, address) : 0,
                     .lastStep = region.lastStep,
                     .isMentioned = mentioned_.contains(address + layout_.base)});
  };
  const auto isNew = [&](std::uint32_t address) { return !mentioned_.contains(address + layout_.base); };
  const auto middle = std::upper_bound(region.things.begin(), region.things.end(), last);
  std::int32_t step = 0;
  for (auto at = middle; at != region.things.end() && *at - last < kFarthest && step < kStepsAhead; ++at) {
    if (isNew(*at)) add(*at, ++step);
  }
  step = 0;
  for (auto at = middle;
       at != region.things.begin() && last - *std::prev(at) < kFarthest && step > -kStepsBack; --at) {
    if (isNew(*std::prev(at))) add(*std::prev(at), --step);
  }
}

void AddressBook::findNext(std::uint64_t kind) {
  next_.clear();
  for (std::uint32_t i = 0; i < regions_.size(); ++i) {
    const auto last = lastOfKind_.find(hashOf({kind, i}));
    if (last != lastOfKind_.end()) addAround(i, last->second, true);
    addAround(i, regions_[i].last, false);
  }
}

void AddressBook::mention(std::uint32_t address, std::uint64_t kind) {
  if (!layout_.isAddress(address) || !mentioned_.insert(address).second) return;
  const std::uint32_t place = (address - layout_.base) / 4 * 4;
  for (std::uint32_t i = 0; i < regions_.size(); ++i) {
    Region& region = regions_[i];
    if (place < region.start || place >= region.end) continue;
    region.lastStep = std::min<std::uint32_t>((place - region.last) / 4 + 8, 16);
    region.last = place;
    lastOfKind_[hashOf({kind, i})] = place;
  }
}

}  // namespace silpack::ooffice
