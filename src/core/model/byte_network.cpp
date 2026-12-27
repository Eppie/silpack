#include "core/model/byte_network.h"

#include <array>

namespace silpack {
namespace {

SequenceNetwork::Options withByteTokens(SequenceNetwork::Options options) {
  options.tokens = 256;
  return options;
}

}  // namespace

ByteNetwork::ByteNetwork(const SequenceNetwork::Options& options)
    : network_(withByteTokens(options)), output_(network_.addOutput(256)) {
  chances_ = network_.forecast(output_);
}

void ByteNetwork::next(std::uint8_t byte) {
  network_.learn(byte);
  const std::array<std::uint32_t, 1> tokens = {byte};
  network_.advance(tokens);
  chances_ = network_.forecast(output_);
}

}  // namespace silpack
