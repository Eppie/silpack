#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "core/file_model.h"
#include "core/model/byte_network.h"

namespace silpack::mozilla {

// What the shared model gets to know about the names of symbols. They end with a zero. C++
// compilers put types in the names of procedures: OnStop__14nsStreamXferOpXP10nsIRequestUi is a
// method of the class with the 14 letters after the number, and takes a pointer to a class with 10
// letters and an unsigned integer.
class NameModel final : public FileModel {
 public:
  explicit NameModel(const History& history) : FileModel(history) {}

  void next(std::uint8_t byte) override;
  std::vector<Context> contexts() const override;
  std::vector<Aspect> aspects() const override;
  int tableBits() const override { return 19; }
  std::size_t tableWays() const override { return 8; }
  LearningRates learningRates() const override {
    return {.first = 0.0015f,
            .firstLate = 0.0004f,
            .firstHalfway = 1500000.0f,
            .second = 0.002f,
            .firstSetLate = 0.4f,
            .firstSetHalfway = 100000.0f,
            .refiner = 0.012f};
  }
  std::size_t byteForecasts() const override { return 1; }
  std::span<const float> byteForecast(std::size_t) const override { return bytes_.chances(); }

  std::uint64_t currentUnit() const override { return part_; }

 private:
  // The parts of a name.
  enum Phase : std::size_t { kMethod, kClass, kParameters, kPhases };

  // Hashes of the parts of a name.
  struct Name {
    std::uint64_t whole = 0;
    std::uint64_t method = 0;
    std::uint64_t owner = 0;
    std::uint64_t parameters = 0;
    std::string ownerText;
  };

  void endPart();
  /// Adds to the class or the parameters.
  void addToType(std::uint8_t byte);
  /// The letter that the previous name has at this place in its class, or 0.
  std::uint64_t letterBefore() const;

  ByteNetwork bytes_{{.tokens = 4096, .cells = 144, .horizon = 64, .outputRate = 0.035f}};
  Name name_;                     // so far
  std::array<Name, 2> previous_;  // the latest first
  Phase phase_ = kMethod;
  std::size_t count_ = 0;                 // the number in front of a class, as far as it is known
  std::size_t lettersLeft_ = 0;           // of a class
  std::uint64_t part_ = 0;                // hash of the current class, type or word
  std::array<std::uint64_t, 2> parts_{};  // the ones before that
  std::size_t partNumber_ = 0;
  bool followsOwner_ = true;  // whether the class has been the same as in the previous name so far
};

}  // namespace silpack::mozilla
