#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <string_view>
#include <vector>

#include "core/bytes.h"
#include "core/contexts/context.h"
#include "core/input/history.h"
#include "core/model/mixer_context.h"

namespace silpack {

// What a particular kind of file adds to the shared model. Every function has a default
// that adds nothing, so a new kind of file can start empty and grow.
class FileModel {
 public:
  /// `history` must outlive this object.
  explicit FileModel(const History& history) : history_(history) {}
  FileModel(const FileModel&) = delete;
  FileModel& operator=(const FileModel&) = delete;
  virtual ~FileModel() = default;

  /// Takes in the byte that the history just took in.
  virtual void next(std::uint8_t byte) { static_cast<void>(byte); }

  // Asked once, before the first byte.

  /// Each context has room for the statistics of 2^tableBits() half bytes, in 64 bytes each.
  virtual int tableBits() const { return 20; }
  /// The same for one context, by its name, to give the sparse ones more room.
  virtual int tableBitsOf(std::string_view contextName) const {
    static_cast<void>(contextName);
    return tableBits();
  }

  /// How many neighboring slots each half byte of a context may go in, a power of 2. More
  /// keep more of what is used often, but take longer to look through.
  virtual std::size_t tableWays() const { return 2; }
  /// How fast the mixers and adaptive probability maps learn. The first layer of mixers slows down from `first`
  /// toward `firstLate`, and is halfway there after `firstHalfway` bytes.
  struct LearningRates {
    float first = 0.0015f;
    float firstLate = 0.0015f;
    float firstHalfway = 1e6f;
    float second = 0.004f;
    // Each set of weights of the first layer slows down too, as it is trained; see MixerLayer.
    float firstSetLate = 1.0f;
    float firstSetHalfway = 1.0f;
    float apmRate = 0.02f;
    // Share this fraction of the second layer's prediction error with each
    // first-layer mixer. Optionally normalize the step by input strength.
    float feedbackFraction = 0.0f;
    bool normalize = false;
  };
  /// Review the combined bit prediction against the surviving byte forecasts.
  virtual bool calibrate() const { return false; }
  /// Optional extra calibration by symbol type (1 to 8). Zero disables it.
  virtual std::size_t predictionRole() const { return 0; }
  virtual LearningRates learningRates() const { return {}; }

  // What these return may refer to this object, and is evaluated again for every byte.

  /// These come on top of the contexts that every file gets.
  virtual std::vector<Context> contexts() const { return {}; }
  /// Each of these gets an adaptive probability map of its own, on top of the shared ones. At most 11.
  virtual std::vector<Context> apmContexts() const { return {}; }
  /// Each mixer context gets its own mixer in the first layer.
  virtual std::vector<MixerContext> firstLayerMixerContexts() const { return {}; }
  /// The same for the second layer, which blends the results of the first.
  virtual std::vector<MixerContext> secondLayerMixerContexts() const { return {}; }

  // Asked for every byte.

  /// The unit we are in the middle of, such as a word or a tag, up to this point.
  virtual std::uint64_t currentUnit() const { return history_.token(0); }

  /// A simpler version of the input to look for repeats in as well, such as its text
  /// without the markup. Null if there is none.
  virtual const Bytes* plainText() const { return nullptr; }
  /// Whether the next byte belongs to the plain text.
  virtual bool insidePlainText() const { return false; }

  /// Forecasts of the next byte from models of the file's own, such as networks: how many there
  /// are, the same for every byte, and the chance of each of the 256 values by each.
  virtual std::size_t byteForecasts() const { return 0; }
  virtual std::span<const float> byteForecast(std::size_t which) const {
    static_cast<void>(which);
    return {};
  }

 protected:
  const History& history_;
};

// A predictor creates its model once, after its own history exists. Streams with
// extra state (e.g. a list of text sections) can supply a capturing lambda.
using ModelFactory = std::function<std::unique_ptr<FileModel>(const History&)>;

template <typename Model>
std::unique_ptr<FileModel> makeModel(const History& history) {
  return std::make_unique<Model>(history);
}

}  // namespace silpack
