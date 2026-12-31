#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <vector>

#include "core/bytes.h"
#include "core/memory.h"
#include "core/model/adaptive_bit_probability.h"

namespace silpack {

// Finds the last place where the most recent bytes occurred before, and expects what
// followed there to follow again. Keeps going for a while after a wrong guess, in case
// only a small part differs.
class MatchModel {
 public:
  static constexpr std::size_t kInputs = 2;

  /// Looks for matches of at least `minLength` bytes, and gives up on one after more than
  /// `maxMisses` wrong guesses.
  MatchModel(std::size_t minLength, int maxMisses);

  /// Share matches between streams that have finished their common prefix. Call publish()
  /// once per stream in a fixed order, with all streams paused between blocks.
  static void share(std::span<MatchModel*> models);
  void publish();
  /// Goes on where a stream with the same settings has finished the common prefix.
  void continueFrom(const MatchModel& other);

  /// Call after each byte is added to `history`.
  void next(const Bytes& history);

  std::optional<std::uint8_t> expectedByte() const { return expected_; }
  /// The expected next bit, or nothing if the bits of the byte so far rule the match out.
  /// `partialByte` holds those bits after a leading 1.
  std::optional<int> expectedBit(std::uint32_t partialByte) const;
  /// The length of the match on a coarse scale from 0 to kLengthLevels - 1.
  std::size_t lengthLevel() const;
  static constexpr std::size_t kLengthLevels = 32;

  /// Writes kInputs mixer inputs. If not `active`, they say nothing.
  void predict(std::uint32_t partialByte, bool active, float* inputs);
  void update(int bit);

 private:
  void findMatch(const Bytes& history);

  struct Published {
    struct Occurrence {
      std::uint32_t stream = 0;
      std::uint32_t position = 0;
    };
    std::vector<Bytes> streams;
    std::vector<Occurrence> latest;
  };
  std::shared_ptr<Published> published_;
  std::uint32_t stream_ = 0;
  Bytes pending_;
  std::vector<std::uint32_t> keys_;
  const Bytes* source_ = nullptr;  // null for a match in our own history

  std::size_t minLength_;
  int maxMisses_;
  AlignedVector<std::uint32_t> lastSeen_;  // by hash of minLength_ bytes: the position after them
  std::size_t position_ = 0;             // where the expected byte is; 0 means no match
  std::size_t length_ = 0;
  int misses_ = 0;
  std::optional<std::uint8_t> expected_;
  std::vector<AdaptiveBitProbability> reliability_;  // by length and misses
  AdaptiveBitProbability* situation_ = nullptr;
};

}  // namespace silpack
