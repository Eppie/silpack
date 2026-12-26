#include "context_predictor.h"

#include <utility>

namespace xmlpack {
namespace {

constexpr int kTableBits = 24;
constexpr std::uint64_t kHashMultiplier = 0x9E3779B97F4A7C15;  // 2^64 / golden ratio

}  // namespace

ContextPredictor::ContextPredictor(std::unique_ptr<Context> context)
    : context_(std::move(context)), table_(std::size_t{1} << kTableBits) {
  selectSlot();
}

void ContextPredictor::update(int bit) {
  if (contextValue_) table_[slot_].bit.update(bit);

  partialByte_ = (partialByte_ << 1) | static_cast<std::uint32_t>(bit);
  if (partialByte_ >= 0x100) {
    contextValue_ = context_->next(static_cast<std::uint8_t>(partialByte_));
    partialByte_ = 1;
  }
  selectSlot();
}

void ContextPredictor::selectSlot() {
  if (!contextValue_) return;

  std::uint64_t hash = *contextValue_ * kHashMultiplier;
  hash = ((hash ^ (hash >> 32)) + partialByte_) * kHashMultiplier;
  slot_ = static_cast<std::size_t>(hash >> (64 - kTableBits));

  const auto check = static_cast<std::uint32_t>(hash);
  if (table_[slot_].check != check) table_[slot_] = {.check = check, .bit = {}};
}

}  // namespace xmlpack
