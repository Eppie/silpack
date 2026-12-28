#include "files/ooffice/address_book.h"

#include <algorithm>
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
    if (isStored) {
      for (std::uint32_t at = start; end - at >= 4; at += 4) {
        if (startsSomething(region, at)) region.things.push_back(at);
      }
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
    end += std::min((4 - end % 4) % 4, section.end - end);
    add(layout.importsStart == section.start ? imports : section.start, end, true);
    add(end, i + 1 < layout.sections.size() ? layout.sections[i + 1].address : layout.size, false);
  }
}

bool AddressBook::startsSomething(const Region& region, std::uint32_t address) const {
  if (region.end == layout_.importsEnd) return true;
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
  // Unstored regions can be much larger than the file. Every complete
  // word in them is a candidate, so find nearby addresses arithmetically.
  const std::size_t count = region.isStored ? region.things.size() : (region.end - region.start) / 4;
  const auto addressAt = [&](std::size_t index) {
    return region.isStored ? region.things[index] : region.start + 4 * static_cast<std::uint32_t>(index);
  };
  std::size_t middle = 0;
  if (region.isStored) {
    const auto next = std::upper_bound(region.things.begin(), region.things.end(), last);
    middle = static_cast<std::size_t>(next - region.things.begin());
  } else if (last >= region.start) {
    middle = std::min<std::size_t>(count, (last - region.start) / 4 + 1);
  }

  std::int32_t step = 0;
  for (std::size_t i = middle; i < count && step < kStepsAhead; ++i) {
    const auto address = addressAt(i);
    if (address - last >= kFarthest) break;
    if (isNew(address)) add(address, ++step);
  }
  step = 0;
  for (std::size_t i = middle; i > 0 && step > -kStepsBack; --i) {
    const auto address = addressAt(i - 1);
    if (last - address >= kFarthest) break;
    if (isNew(address)) add(address, --step);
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
