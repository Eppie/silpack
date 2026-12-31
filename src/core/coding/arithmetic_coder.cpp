#include "core/coding/arithmetic_coder.h"

#include <stdexcept>

#include "core/progress.h"

namespace silpack {
namespace {

// Splits [low, high]: a 1 bit takes [low, split], a 0 bit takes [split + 1, high].
// Since p1 < 2^32, low <= split < high whenever low < high, so neither side is empty.
std::uint64_t splitPoint(std::uint64_t low, std::uint64_t high, BitProbability32 p1) {
  const std::uint64_t range = high - low;
  return low + (range >> 32) * p1 + (((range & 0xFFFFFFFF) * p1) >> 32);
}

bool leadingByteSettled(std::uint64_t low, std::uint64_t high) { return ((low ^ high) >> 56) == 0; }

}  // namespace

void ArithmeticEncoder::encode(int bit, BitProbability32 p1) {
  const std::uint64_t split = splitPoint(low_, high_, p1);
  if (bit) {
    high_ = split;
  } else {
    low_ = split + 1;
  }
  while (leadingByteSettled(low_, high_)) {
    output_.push_back(static_cast<std::uint8_t>(high_ >> 56));
    progress::addCoded(1);
    low_ <<= 8;
    high_ = (high_ << 8) | 0xFF;
  }
}

void ArithmeticEncoder::finish() {
  // The leading bytes of low and high differ, so this byte followed by zeros lies
  // between them.
  output_.push_back(static_cast<std::uint8_t>((low_ >> 56) + 1));
}

ArithmeticDecoder::ArithmeticDecoder(ByteView input, std::size_t limit) : input_(input), limit_(limit) {
  if (input.empty() || input.back() == 0) throw std::runtime_error("missing arithmetic terminator");
  for (int i = 0; i < 8; ++i) code_ = (code_ << 8) | nextByte();
}

int ArithmeticDecoder::decode(BitProbability32 p1) {
  const std::uint64_t split = splitPoint(low_, high_, p1);
  const int bit = code_ <= split ? 1 : 0;
  if (bit) {
    high_ = split;
  } else {
    low_ = split + 1;
  }
  while (leadingByteSettled(low_, high_)) {
    low_ <<= 8;
    high_ = (high_ << 8) | 0xFF;
    code_ = (code_ << 8) | nextByte();
  }
  return bit;
}

std::uint8_t ArithmeticDecoder::nextByte() {
  if (position_ < input_.size()) {
    progress::addCoded(1);
    return input_[position_++];
  }
  if (position_ - input_.size() >= 7) throw std::runtime_error("truncated arithmetic stream");
  ++position_;
  return 0;
}

std::size_t ArithmeticDecoder::checkedSize(std::size_t bytes) const {
  if (bytes > limit_) throw std::runtime_error("decoded size exceeds limit");
  return bytes;
}

void ArithmeticDecoder::finish() const {
  // After removing every settled byte, the 64-bit register must contain
  // exactly the byte from ArithmeticEncoder::finish followed by seven zeros.
  const auto expected = ((low_ >> 56) + 1) << 56;
  if (position_ != input_.size() + 7 || code_ != expected)
    throw std::runtime_error("invalid arithmetic terminator or trailing data");
}

}  // namespace silpack
