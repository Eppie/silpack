#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include "core/memory.h"
#include "core/model/aspect.h"
#include "core/model/mixer.h"
#include "core/team.h"

namespace silpack {

/// A set of weights that has been trained `halfway` times learns at (1 + `late`) / 2 of the
/// rate, and approaches `late` of it.
struct MixerTraining {
  float late = 1.0f;
  float halfway = 1.0f;
  float feedback = 0.0f;
  float combined = 0.5f;
};

// Where we are within the current byte.
struct BitPosition {
  std::uint32_t partialByte = 1;  // the bits of the byte so far, after a leading 1
  std::size_t bitsSeen = 0;       // how many bits that is
  std::size_t matched = 0;        // 0 if no match model expects anything, else 1 + the expected bit
};

// Mixers that all see the same inputs, but each pick their weights by a different aspect
// of the situation.
class MixerLayer {
 public:
  MixerLayer(std::vector<Aspect> aspects, std::size_t inputs, float initialWeight);

  /// A group of identical layers can share training between blocks. The first
  /// holds the list of participants, which must outlive all calls to publish().
  static void share(std::span<MixerLayer*> layers);
  void publish(std::size_t worker, std::size_t workers);
  /// Takes over everything that an identical layer has learned.
  void continueFrom(const MixerLayer& other) {
    values_ = other.values_;
    mixers_ = other.mixers_;
    results_ = other.results_;
  }

  std::size_t size() const { return mixers_.size(); }

  /// Call at the start of each byte, once everything that the aspects look at is current.
  void beginByte();

  /// Returns one blend per mixer, as logits, padded with zeros to a multiple of
  /// Mixer::kLanes.
  std::span<const float> mix(std::span<const float> inputs, const BitPosition& at) {
    mix(inputs, at, {0, mixers_.size()});
    return results_;
  }
  /// Only for some of the mixers. Different threads can do different ones.
  void mix(std::span<const float> inputs, const BitPosition& at, Range some);

  /// Asks for the memory of the weights that mix() is going to use, for some of the mixers.
  void prefetch(const BitPosition& at, Range some) const {
    for (std::size_t i = some.begin; i < some.end; ++i) mixers_[i].prefetch(setOf(i, at));
  }

  /// Second-layer mixers use a single rate regardless of previous training.
  void update(std::span<const float> inputs, int bit, float learningRate) {
    for (Mixer& mixer : mixers_) mixer.update(inputs, bit, learningRate);
  }

  /// Trains the weights that the last mix() used. Weights that have had little training
  /// learn faster, by up to a factor of 1 + `newSetBoost`.
  void update(std::span<const float> inputs, int bit, float learningRate, float newSetBoost,
              MixerTraining training = {}) {
    update(inputs, bit, learningRate, newSetBoost, training, {0, mixers_.size()});
  }
  void update(std::span<const float> inputs, int bit, float learningRate, float newSetBoost,
              MixerTraining training, Range some);

  std::span<const float> results() const { return results_; }

 private:
  std::size_t setOf(std::size_t mixer, const BitPosition& at) const;

  std::vector<MixerLayer*> peers_;
  std::vector<std::vector<std::uint32_t>> previousCounts_;
  std::vector<Aspect> aspects_;
  std::vector<std::size_t> values_;
  std::vector<Mixer> mixers_;
  AlignedVector<float> results_;
};

}  // namespace silpack
