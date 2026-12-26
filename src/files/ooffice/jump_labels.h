#pragma once

#include <cstddef>
#include <cstdint>
#include <map>

#include "files/ooffice/machine.h"

namespace silpack::ooffice {

// Places ahead in the function that earlier instructions jump to.
class JumpLabels {
 public:
  struct Label {
    Machine::Snapshot machine;   // at the first jump to it
    std::uint64_t source = 0;    // the form of that jump
    std::uint32_t jumpedAt = 0;  // when it was, in instructions
    int references = 0;
  };
  using Map = std::map<std::uint32_t, Label>;

  void clear() { labels_.clear(); }
  void add(std::uint32_t position, const Machine& machine, const CodeInstruction& jump, std::uint32_t now) {
    const auto [label, isNew] = labels_.try_emplace(position);
    if (isNew) label->second = {machine.snapshot(), jump.form, now, 0};
    ++label->second.references;
  }
  /// The label at `position`, or null.
  const Label* at(std::uint32_t position) const {
    const auto found = labels_.find(position);
    return found == labels_.end() ? nullptr : &found->second;
  }
  /// Removes all labels up to and including `position`.
  void removeUpTo(std::uint32_t position) { labels_.erase(labels_.begin(), labels_.upper_bound(position)); }

  bool empty() const { return labels_.empty(); }
  std::size_t size() const { return labels_.size(); }
  /// The labels from `position` on, nearest first.
  Map::const_iterator from(std::uint32_t position) const { return labels_.lower_bound(position); }
  Map::const_iterator end() const { return labels_.end(); }

  /// Bytes to the next label after `position`, or kFar if it is not nearer than that.
  std::uint32_t distance(std::uint32_t position) const {
    const auto next = labels_.upper_bound(position);
    return next == labels_.end() || next->first - position > kFar ? kFar : next->first - position;
  }
  static constexpr std::uint32_t kFar = 99;

 private:
  Map labels_;
};

}  // namespace silpack::ooffice
