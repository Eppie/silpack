#include "core/model/byte_network.h"

#include <vector>

namespace silpack {
namespace {

SequenceNetwork::Options withByteTokens(SequenceNetwork::Options options) {
  options.tokens += 256;
  return options;
}

}  // namespace

ByteNetwork::ByteNetwork(const SequenceNetwork::Options& options)
    : network_(withByteTokens(options)), output_(network_.addOutput(256)) {
  chances_ = network_.forecast(output_);
}

void ByteNetwork::next(std::uint8_t byte, std::span<const std::uint32_t> hints) {
  network_.learn(byte);
  tokens_.assign(1, byte);
  for (const std::uint32_t hint : hints) tokens_.push_back(256 + hint);
  network_.advance(tokens_);
  chances_ = network_.forecast(output_);
}

}  // namespace silpack
