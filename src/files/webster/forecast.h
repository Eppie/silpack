#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <future>
#include <memory>
#include <span>
#include <vector>

#include "core/bytes.h"
#include "core/input/history.h"
#include "core/model/byte_network.h"
#include "files/webster/entry_state.h"

namespace silpack::webster {

// On decoding, forecast one byte at a time. On encoding, the text is already available,
// so each network can work on the next block while the mixers code the current one.
// Both paths give the network the same bytes in order, and it can see only their past.
template <typename Model>
class Forecast {
 public:
  explicit Forecast(ByteView source) {
    std::ranges::copy(model_.chances(), first_.begin());
    chances_ = first_;
    if (!source.empty()) {
      producer_ = std::make_unique<Producer>();
      schedule(source);
    }
  }
  Forecast(const Forecast&) = delete;
  Forecast& operator=(const Forecast&) = delete;

  void next(std::uint8_t byte, const EntryState& state) {
    if (!producer_) {
      model_.next(byte, state);
      chances_ = model_.chances();
    } else {
      if (pos_ == block_.size()) {
        block_ = pending_.get();
        pos_ = 0;
        if (!remaining_.empty()) schedule(remaining_);
      }
      chances_ = block_[pos_++];
    }
    const auto best = std::max_element(chances_.begin(), chances_.end());
    favorite_ = static_cast<std::size_t>(best - chances_.begin());
    confidence_ = std::min<std::size_t>(static_cast<std::size_t>(*best * 8), 7);
  }

  std::span<const float> chances() const { return chances_; }
  std::size_t confidence() const { return confidence_; }
  std::size_t favorite() const { return favorite_; }

 private:
  using Chances = std::array<float, 256>;
  static constexpr std::size_t kBlock = 8192;
  struct Producer {
    History history;
    EntryState state{history};
  };

  void schedule(ByteView source) {
    const auto bytes = source.first(std::min(kBlock, source.size()));
    remaining_ = source.subspan(bytes.size());
    pending_ = std::async(std::launch::async, [this, bytes] {
      std::vector<Chances> block(bytes.size());
      for (std::size_t i = 0; i < bytes.size(); ++i) {
        producer_->history.next(bytes[i]);
        producer_->state.next(bytes[i]);
        model_.next(bytes[i], producer_->state);
        std::ranges::copy(model_.chances(), block[i].begin());
      }
      return block;
    });
  }

  Model model_;
  Chances first_{};
  std::span<const float> chances_;
  std::size_t favorite_ = 0;
  std::size_t confidence_ = 0;
  std::unique_ptr<Producer> producer_;
  ByteView remaining_;
  std::size_t pos_ = 0;
  std::vector<Chances> block_;
  std::future<std::vector<Chances>> pending_;  // join the worker before destroying its state
};

// A byte network with hints from the dictionary about the next letter.
class SpellingForecast {
 public:
  void next(std::uint8_t byte, const EntryState& state);
  std::span<const float> chances() const { return bytes_.chances(); }

 private:
  static constexpr std::uint32_t kHead = EntryState::kPlaces;
  static constexpr std::uint32_t kForeign = kHead + 256;
  static constexpr std::uint32_t kPart = kForeign + 256;
  static constexpr std::uint32_t kWord = kPart + 256;
  static constexpr std::uint32_t kHints = kWord + 8192;

  ByteNetwork bytes_{{.tokens = kHints, .cells = 192, .horizon = 64, .rate = 0.002f, .outputRate = 0.04f}};
  bool wasWord_ = false;
};

}  // namespace silpack::webster
