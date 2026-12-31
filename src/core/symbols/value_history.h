#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include "core/memory.h"
#include "core/model/prefix_probability_tree.h"

namespace silpack {

// Given a field's forecast, score the values seen in similar situations.
// Use the whole value before asking for individual bits. A guess for the
// low bits can then influence the first bit, too.
class ValueHistory {
 public:
  // The same number of clues and values on every call, as in FieldModel.
  void begin(std::span<const std::uint64_t> clues, std::span<const float> forecast);
  void predict(float* inputs, std::uint32_t partial) const;
  std::span<const float> probabilities() const { return probabilities_; }
  void update(std::uint32_t actual);

 private:
  struct Entry {
    std::uint32_t tag = 0;
    std::uint32_t seen = 0;
    std::uint32_t last = 0;
    std::array<std::uint8_t, 4> value{};
    std::array<std::uint8_t, 4> count{};

    void record(std::uint8_t byte);
  };
  struct Weight {
    float offset = 0;
    float squares = 0;
  };
  struct Term {
    std::size_t index;
    std::uint32_t value;
  };

  void add(std::size_t index, std::uint32_t value);

  std::uint32_t time_ = 0;
  std::array<std::uint32_t, 256> last_{};
  AlignedVector<Entry> memory_;
  std::vector<Entry*> current_;
  std::vector<Weight> weights_;
  std::vector<Term> terms_;
  std::vector<float> probabilities_;
  PrefixProbabilityTree tree_;  // of them
};

}  // namespace silpack
