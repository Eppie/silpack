#pragma once

#include <array>
#include <cstdint>
#include <span>

#include "files/mozilla/field_match.h"
#include "files/mozilla/field_scores.h"

namespace silpack::mozilla {

// The compiler favors particular registers. Others are likely because of something done
// to them recently, regardless of their number. Score all 32 alternatives by both.
class RegisterForecast {
 public:
  void reset();
  void observe(std::uint32_t word);

  struct Field {
    std::uint32_t operation;
    std::uint32_t function;
    std::uint32_t first;
    std::uint32_t second;
    std::uint32_t position;
    bool isDestination;
    bool isOperand;
  };
  std::span<const float> forecast(const Field& field);
  void learn(std::uint32_t actual);

 private:
  static constexpr std::size_t kCount = 32;
  struct Register {
    std::uint32_t written = 0;
    std::uint32_t read = 0;
    std::uint32_t writer = 0;
    std::uint32_t reader = 0;
    std::uint32_t uses = 0;

    // How the current value was made and how this register was used
    // before it. A set bit in inputs marks a register read by the writer.
    std::uint32_t writes = 0, previousWrite = 0, previousReader = 0, inputs = 0;
    std::uint32_t function = 0, base = 0, readerPosition = 0;
    std::uint32_t firstUse = 0, block = 0;
  };
  // Two bits per instruction. Values 1 and 2 are the first and second
  // reads and 3 marks a write or both reads.
  std::array<std::uint32_t, kCount> events_{};
  std::uint32_t lastBranch_ = 0, lastPair_ = 0, priorOperation_ = 0, blocks_ = 0;
  std::array<Register, kCount> registers_{};
  std::uint32_t clock_ = 0;
  std::uint32_t lastCall_ = 0;
  std::uint32_t lastOperation_ = 0;
  std::uint32_t previousWrite_ = 0;
  FieldScores<kCount, 68> scores_;
  FieldMatch<kCount> match_;
  std::span<const float> chances_;
  std::uint32_t lastRead_ = 0;
  std::uint32_t lastTemp_ = 0;
  std::uint32_t lastSaved_ = 0;
  std::uint32_t saved_ = 0;
  std::uint32_t arguments_ = 0;
  std::uint32_t nextArgument_ = 0;
};

}  // namespace silpack::mozilla
