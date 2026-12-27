#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <utility>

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

  // Until a short branch is resolved, its target is an instruction index in a
  // separate range above the image. Several branches can share the same target.
  static constexpr std::uint32_t kForward = 0x40000000;
  std::uint32_t nextInstruction() const { return current_ + 1; }
  std::uint32_t advance(std::uint32_t instruction, std::uint32_t position) {
    current_ = kForward + instruction;
    if (labels_.empty() || labels_.rbegin()->first < current_) return current_;
    auto entry = labels_.extract(current_);
    if (!entry.empty()) {
      entry.key() = position;
      const auto result = labels_.insert(std::move(entry));
      if (!result.inserted) result.position->second.references += result.node.mapped().references;
    }
    return current_;
  }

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

  /// Form of the jump to the nearest pending short-branch target.
  std::uint64_t branch() const {
    const auto next = labels_.upper_bound(current_);
    return next == labels_.end() ? 0 : next->second.source;
  }
  /// Distance to the nearest label in bytes for ordinary targets and in instructions
  /// for forward short branches. This is a prediction feature, capped at kFar.
  std::uint32_t distance(std::uint32_t position) const {
    const auto next = labels_.upper_bound(position);
    const auto future = labels_.upper_bound(current_);
    auto dist = next == labels_.end() || next->first - position > kFar ? kFar : next->first - position;
    if (future != labels_.end() && future->first - current_ < dist) dist = future->first - current_;
    return dist;
  }
  static constexpr std::uint32_t kFar = 99;

 private:
  Map labels_;
  std::uint32_t current_ = kForward;
};

}  // namespace silpack::ooffice
