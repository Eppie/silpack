#pragma once

#include <cstddef>
#include <cstdint>

#include "contexts/xml_state.h"

namespace xmlpack {

// Decides which of the mixer's weight sets to use for each byte. Which inputs deserve
// trust depends on where we are, and one set of weights can only learn an average.
class WeightSelector {
 public:
  virtual ~WeightSelector() = default;

  virtual std::size_t setCount() const = 0;

  /// Takes in the byte just completed and returns the set for the next one, which must be
  /// less than setCount(). The first byte of the stream uses set 0.
  virtual std::size_t next(std::uint8_t byte) = 0;
};

/// One set each for text, tags and attribute values.
class XmlPartSelector final : public WeightSelector {
 public:
  std::size_t setCount() const override { return 3; }

  std::size_t next(std::uint8_t byte) override {
    xml_.next(byte);
    if (xml_.insideText()) return 0;
    return xml_.insideAttribute() ? 2 : 1;
  }

 private:
  XmlState xml_;
};

}  // namespace xmlpack
