#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <vector>

#include "adaptive_bit.h"
#include "context.h"
#include "predictor.h"

namespace xmlpack {

// Predicts each bit from what followed the same context before. The context and the
// bits already seen of the current byte hash to one slot in a fixed-size table. A slot
// remembers who owns it; when a different context lands there, it takes the slot over
// and starts from scratch, so contexts never read each other's statistics.
class ContextPredictor final : public Predictor {
 public:
  explicit ContextPredictor(std::unique_ptr<Context> context);

  Probability p1() const override { return contextValue_ ? table_[slot_].bit.p1() : kNoOpinion; }
  void update(int bit) override;

 private:
  static constexpr Probability kNoOpinion = 1 << 15;  // 1/2

  struct Slot {
    std::uint32_t check = 0;  // identifies the owning context
    AdaptiveBit bit;
  };

  void selectSlot();

  std::unique_ptr<Context> context_;
  std::optional<std::uint64_t> contextValue_ = 0;
  std::uint32_t partialByte_ = 1;  // bits of the current byte behind a leading 1
  std::vector<Slot> table_;
  std::size_t slot_ = 0;
};

}  // namespace xmlpack
