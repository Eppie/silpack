#include "core/model/byte_network.h"

#include <vector>

namespace silpack {
namespace {

GruPredictor::Options withByteTokens(GruPredictor::Options options) {
  options.tokenCount += 256;
  return options;
}

}  // namespace

ByteNetwork::ByteNetwork(const GruPredictor::Options& options)
    : network_(withByteTokens(options)), outputHead_(network_.addOutputHead(256)) {
  probabilities_ = network_.forecast(outputHead_);
}

void ByteNetwork::next(std::uint8_t byte, std::span<const std::uint32_t> hints) {
  network_.learn(byte);
  tokens_.assign(1, byte);
  for (const std::uint32_t hint : hints) tokens_.push_back(256 + hint);
  network_.advance(tokens_);
  probabilities_ = network_.forecast(outputHead_);
}

}  // namespace silpack
