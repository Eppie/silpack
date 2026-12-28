#include "core/model/logit_correction.h"

#include <algorithm>

#include "core/hash.h"

namespace silpack {
namespace {

constexpr float kMaxSquares = 120.0f;

}  // namespace

void LogitCorrection::begin(std::span<const std::uint64_t> clues) {
  groups_ = (clues.size() + kSize - 1) / kSize;
  while (all_.size() < groups_) {
    all_.emplace_back();
    all_.back().table = makeZeroed<Offset>(std::size_t{1} << tableBits_);
  }
  for (std::size_t g = 0; g < groups_; ++g) {
    const auto some = clues.subspan(g * kSize, std::min(kSize, clues.size() - g * kSize));
    std::ranges::copy(some, all_[g].clues.begin());
    all_[g].count = some.size();
  }
}

void LogitCorrection::lookUp(Range groups, std::uint32_t partial) {
  // Ask for all the memory first, so that it can arrive at the same time.
  for (std::size_t g = groups.begin; g < groups.end; ++g) {
    Group& group = all_[g];
    for (std::size_t i = 0; i < group.count; ++i) {
      group.found[i] = &group.table[hashOf({group.clues[i], partial}) >> (64 - tableBits_)];
      __builtin_prefetch(group.found[i], 1);
    }
  }
  for (std::size_t g = groups.begin; g < groups.end; ++g) {
    Group& group = all_[g];
    group.values.fill(0.0f);
    group.squares.fill(0.0f);
    for (std::size_t i = 0; i < group.count; ++i) {
      group.values[i] = group.found[i]->value;
      group.squares[i] = group.found[i]->squares;
    }
    group.sum = silpack::sum(sumOfQuarters(Float16::load(group.values.data())));
  }
}

void LogitCorrection::train(Range groups, float error) {
  const Float16 square = Float16::all(error * error);
  const Float16 step = Float16::all(rate_ * error);
  for (std::size_t g = groups.begin; g < groups.end; ++g) {
    Group& group = all_[g];
    const Float16 squares = (Float16::load(group.squares.data()) + square).atMost(Float16::all(kMaxSquares));
    const Float16 values =
        Float16::load(group.values.data()) + step / (Float16::all(1.0f) + squares).squareRoot();
    squares.store(group.squares.data());
    values.store(group.values.data());
    for (std::size_t i = 0; i < group.count; ++i) *group.found[i] = {group.values[i], group.squares[i]};
  }
}

float LogitCorrection::sum() const {
  float total = 0.0f;
  for (std::size_t g = 0; g < groups_; ++g) total += all_[g].sum;
  return total;
}

}  // namespace silpack
