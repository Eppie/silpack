#include "core/symbols/value_history.h"

#include <algorithm>
#include <bit>
#include <cmath>

#include "core/model/logistic.h"

namespace silpack {
namespace {

constexpr std::size_t kSlots = 1 << 20;
constexpr std::size_t kBins = 1024;
constexpr std::size_t kLevels = 32;
constexpr std::size_t kConfidence = 18;
constexpr std::size_t kPerClue = kBins + 4 + 256;

unsigned level(std::uint32_t number) { return static_cast<unsigned>(std::bit_width(number)); }

}  // namespace

void ValueHistory::Entry::record(std::uint8_t byte) {
  // Keep the four most recently used values, along with their counts
  // since they entered the list.
  std::size_t i = 0;
  while (i < count.size() && count[i] && value[i] != byte) ++i;
  const auto occurrences = i == count.size() ? 1 : std::min(255, 1 + count[i]);
  for (std::size_t j = std::min(i, count.size() - 1); j > 0; --j) {
    value[j] = value[j - 1];
    count[j] = count[j - 1];
  }
  value[0] = byte;
  count[0] = static_cast<std::uint8_t>(occurrences);
  ++seen;
}

void ValueHistory::add(std::size_t index, std::uint32_t value) {
  terms_.push_back({index, value});
  chances_[value] += weights_[index].offset;
}

void ValueHistory::begin(std::span<const std::uint64_t> clues, std::span<const float> forecast) {
  const std::size_t specific = 6 * kBins;
  const std::size_t symbols = specific + kPerClue * clues.size();
  const std::size_t votes = symbols + 256 * kConfidence;
  const std::size_t scale = kLevels * (clues.size() + 1);
  ++time_;
  std::array<std::uint32_t, 256> support{}, confidence{};
  if (memory_.empty()) {
    memory_.resize(kSlots);
    weights_.resize(votes + 2 * scale + kBins);
  }
  chances_.resize(forecast.size());
  current_.clear();
  terms_.clear();
  for (std::size_t i = 0; i < forecast.size(); ++i) {
    chances_[i] = 0.8f * naturalLog(forecast[i] + 1e-7f);
    confidence[i] = level(static_cast<std::uint32_t>(forecast[i] * 65536.0f));
  }

  for (std::size_t j = 0; j < clues.size(); ++j) {
    const auto tag = static_cast<std::uint32_t>(clues[j] >> 32);
    Entry& entry = memory_[clues[j] & (kSlots - 1)];
    current_.push_back(&entry);
    if (entry.tag != tag) {
      entry = {};
      entry.tag = tag;
      continue;
    }
    const std::size_t base = specific + j * kPerClue;
    const unsigned visits = std::min(12u, level(entry.seen));
    for (std::size_t k = 0; k < entry.count.size() && entry.count[k]; ++k) {
      const unsigned b = entry.value[k];
      const unsigned count = level(entry.count[k]);
      const std::size_t bin = visits * 64 + count * 4 + k;
      // Learn from frequency and recency for this clue and across all clues.
      add(base + bin, b);
      add(bin, b);
      add(base + kBins + k, b);
      if (k == 0) {
        ++support[b];
        add(kBins + visits * 64 + level(time_ - entry.last), b);
        add(2 * kBins + visits * 64 + level(time_ - last_[b]), b);
        add(3 * kBins + visits * 64 + confidence[b], b);
        add(base + kBins + 4 + b, b);
      }
      add(4 * kBins + count * 64 + confidence[b], b);
      add(5 * kBins + visits * 64 + confidence[b], b);
    }
  }

  // Compare the vote of the most recent values to the recurrent forecast.
  for (unsigned b = 0; b < forecast.size(); ++b) {
    if (support[b] == 0 && confidence[b] < 6) continue;
    const unsigned age = std::min(level(time_ - last_[b]), 31u);
    add(symbols + confidence[b] * 256 + b, b);
    add(votes + support[b] * kLevels + confidence[b], b);
    add(votes + 2 * scale + age * kLevels + confidence[b], b);
    add(votes + scale + support[b] * kLevels + age, b);
  }
  const float highest = *std::max_element(chances_.begin(), chances_.end());
  float sum = 0;
  for (float& p : chances_) {
    p = exponential(std::max(p - highest, -32.0f));
    sum += p;
  }
  for (float& p : chances_) p /= sum;
}

void ValueHistory::predict(float* inputs, std::uint32_t partial, int bitsLeft) const {
  const std::size_t half = std::size_t{1} << (bitsLeft - 1);
  const float* slice = chances_.data() + (partial * 2 * half - chances_.size());
  float zeros = 1e-7f, ones = 1e-7f;
  for (std::size_t i = 0; i < half; ++i) {
    zeros += slice[i];
    ones += slice[half + i];
  }
  inputs[0] = naturalLog(ones / zeros);
  inputs[1] = (ones - zeros) / (ones + zeros);
}

void ValueHistory::update(std::uint32_t actual) {
  for (const auto& [index, value] : terms_) {
    const float error = (value == actual ? 1.0f : 0.0f) - chances_[value];
    Weight& w = weights_[index];
    w.squares = std::min(3000.0f, w.squares + error * error);
    w.offset += 0.022f * error / std::sqrt(1.0f + w.squares);
  }
  last_[actual] = time_;
  for (Entry* entry : current_) {
    entry->record(static_cast<std::uint8_t>(actual));
    entry->last = time_;
  }
}

}  // namespace silpack
