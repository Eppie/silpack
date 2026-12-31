#pragma once

#include <algorithm>
#include <array>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "core/symbols/symbol_coder.h"

namespace silpack::mozilla {

// The linker tends to walk the same classes in similar order for methods,
// virtual tables, type records, and exception signatures. At the start of
// a class name, mix those continuations into the normal bit forecast.
// Feed the original bits to the name model even when a guess is exact.
class NameOrder {
  static constexpr std::array<std::string_view, 9> prefixes_{
      "__vtbl_",          "__T_",     "__cxxexsig", "__LSG__iid__L0__GetIID__", "__ct__", "__dt__",
      "QueryInterface__", "AddRef__", "Release__"};
  static constexpr std::size_t kVtablePrefix = 0, kTypePrefix = 1, kLongestPrefix = 3, kFirstMethod = 4;
  static constexpr std::size_t kNoFamily = prefixes_.size();
  static constexpr std::size_t kMaxName = 4096;
  enum Order : std::size_t { kMethod, kVtable, kType, kAny, kOrders };
  static constexpr std::size_t kGuesses = kOrders + 1;

  struct Owner {
    std::string spelling;
    std::array<std::size_t, kOrders> index{};
    unsigned used = 0;
  };
  using Scores = std::array<double, kGuesses + 1>;
  std::array<Scores, kNoFamily> learned_{};
  std::unordered_map<std::string, Owner> owners_;
  // Map elements stay at the same addresses when the map grows.
  std::array<std::vector<Owner*>, kOrders> orders_;
  std::array<std::array<std::size_t, kOrders>, kNoFamily> cursors_{};
  const Owner* previous_ = nullptr;
  std::string name_;
  std::size_t family_ = kNoFamily;
  std::array<const Owner*, kGuesses> candidates_{};
  Scores weights_{};
  bool active_ = false;

  // Each cursor points just past the last owner seen in both groups.
  // Skip owners already used by the current family.
  void propose() {
    for (std::size_t i = 0; i < kOrders; ++i) {
      const auto& sequence = orders_[i];
      auto j = cursors_[family_][i];
      while (j < sequence.size() && (sequence[j]->used & (1u << family_))) ++j;
      candidates_[i] = j < sequence.size() ? sequence[j] : nullptr;
    }
    candidates_.back() = previous_;
    weights_ = learned_[family_];
    // The ordinary forecast also stands in for absent candidates.
    for (auto& v : weights_) v += 1;
    weights_.back() += kGuesses - 1;
    active_ = true;
  }

  void finishName() {
    // A group of section names marks a new library. On arbitrary input
    // periodically clear the dictionary to keep its memory bounded.
    if (name_ == ".rconst" || owners_.size() >= 32768) {
      owners_.clear();
      for (auto& order : orders_) order.clear();
      cursors_ = {};
      previous_ = nullptr;
      return;
    }
    // A method ends in two underscores followed by a decimal length.
    std::size_t start = 0;
    if (family_ != kNoFamily)
      start = prefixes_[family_].size();
    else {
      for (std::size_t i = 1; i + 2 < name_.size(); ++i) {
        if (name_[i] == '_' && name_[i + 1] == '_' && name_[i + 2] >= '1' && name_[i + 2] <= '9') {
          start = i + 2;
          break;
        }
      }
    }
    if (!start || start >= name_.size()) return;
    std::size_t length = 0;
    const auto* begin = name_.data() + start;
    const auto* end = name_.data() + name_.size();
    const auto number = std::from_chars(begin, end, length);
    if (number.ec != std::errc{} || !length || length > static_cast<std::size_t>(end - number.ptr)) return;
    const auto spelling = name_.substr(start, static_cast<std::size_t>(number.ptr - begin) + length);
    auto& owner = owners_[spelling];
    if (owner.spelling.empty()) owner.spelling = spelling;
    if (family_ != kNoFamily) {
      for (std::size_t i = 0; i < kOrders; ++i)
        if (owner.index[i]) cursors_[family_][i] = owner.index[i];
      owner.used |= 1u << family_;
    }
    const auto add = [&](Order i) {
      if (owner.index[i]) return;
      orders_[i].push_back(&owner);
      owner.index[i] = orders_[i].size();
    };
    if (family_ >= kFirstMethod) add(kMethod);
    if (family_ == kVtablePrefix && number.ptr + length == end) add(kVtable);
    if (family_ == kTypePrefix) add(kType);
    add(kAny);
    previous_ = &owner;
  }

  void observe(std::uint8_t byte) {
    if (!byte) {
      active_ = false;
      if (name_.size() <= kMaxName) finishName();
      name_.clear();
      family_ = kNoFamily;
    } else if (name_.size() <= kMaxName) {
      name_.push_back(static_cast<char>(byte));
      if (name_.size() > kMaxName) active_ = false;
      if (family_ == kNoFamily && name_.size() <= prefixes_[kLongestPrefix].size()) {
        for (std::size_t j = 0; j < kNoFamily; ++j)
          if (name_ == prefixes_[j]) {
            family_ = j;
            propose();
            break;
          }
      }
    }
  }

  int codeBit(SymbolCoder& coder, int bit, BitProbability32 p, int shift) {
    const auto at = name_.size() - prefixes_[family_].size();
    // Keep a fallback even after an unusually long matching prefix.
    weights_.back() = std::max(weights_.back(), 1.e-14);
    Scores candidateScores{};
    double total = 0, ones = 0;
    for (std::size_t i = 0; i < weights_.size(); ++i) {
      candidateScores[i] = i < kGuesses && candidates_[i]
                               ? (static_cast<std::uint8_t>(candidates_[i]->spelling[at]) >> shift) & 1
                               : p * 0x1p-32;
      total += weights_[i];
      ones += weights_[i] * candidateScores[i];
    }
    const auto mixed = std::clamp(ones / total * 0x1p32, 1., 4294967295.);
    bit = coder.codeBit(bit, static_cast<BitProbability32>(mixed));
    double mass = 0;
    bool any = false, complete = false;
    for (std::size_t i = 0; i < weights_.size(); ++i) {
      weights_[i] *= bit ? candidateScores[i] : 1. - candidateScores[i];
      mass += weights_[i];
      if (i >= kGuesses || !candidates_[i]) continue;
      if (weights_[i] == 0)
        candidates_[i] = nullptr;
      else {
        any = true;
        if (!shift && at + 1 == candidates_[i]->spelling.size()) complete = true;
      }
    }
    // An agreeing candidate increasingly displaces the baseline as
    // matching bytes accumulate. Learn one credit per completed prediction.
    if (!any || complete) {
      auto& prior = learned_[family_];
      for (std::size_t i = 0; i < prior.size(); ++i) prior[i] = .996 * prior[i] + weights_[i] / mass;
      active_ = false;
    }
    return bit;
  }

 public:
  NameOrder() = default;
  NameOrder(const NameOrder&) = delete;
  NameOrder& operator=(const NameOrder&) = delete;

  template <typename Predictor>
  std::uint8_t code(SymbolCoder& coder, Predictor& predictor, std::uint8_t byte) {
    unsigned value = 0;
    for (int shift = 7; shift >= 0; --shift) {
      int bit = (byte >> shift) & 1;
      const auto bitProbability = predictor.p1();
      bit = active_ ? codeBit(coder, bit, bitProbability, shift) : coder.codeBit(bit, bitProbability);
      predictor.update(bit);
      value = value * 2 + static_cast<unsigned>(bit);
    }
    observe(static_cast<std::uint8_t>(value));
    return static_cast<std::uint8_t>(value);
  }
};

}  // namespace silpack::mozilla
