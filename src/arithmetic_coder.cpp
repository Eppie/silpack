#include "arithmetic_coder.h"

namespace xmlpack {
namespace {

// Splits [low, high]: a 1 bit takes [low, split], a 0 bit takes [split + 1, high].
// Since p1 < 2^16, low <= split < high whenever low < high, so neither side is empty.
std::uint32_t splitPoint(std::uint32_t low, std::uint32_t high, Probability p1) {
  const std::uint64_t range = high - low;
  return low + static_cast<std::uint32_t>((range * p1) >> 16);
}

bool leadingByteSettled(std::uint32_t low, std::uint32_t high) {
  return ((low ^ high) >> 24) == 0;
}

}  // namespace

void ArithmeticEncoder::encode(int bit, Probability p1) {
  const std::uint32_t split = splitPoint(low_, high_, p1);
  if (bit) {
    high_ = split;
  } else {
    low_ = split + 1;
  }
  while (leadingByteSettled(low_, high_)) {
    output_.push_back(static_cast<std::uint8_t>(high_ >> 24));
    low_ <<= 8;
    high_ = (high_ << 8) | 0xFF;
  }
}

void ArithmeticEncoder::finish() {
  // The leading bytes of low and high differ, so this byte followed by zeros lies
  // between them.
  output_.push_back(static_cast<std::uint8_t>((low_ >> 24) + 1));
}

ArithmeticDecoder::ArithmeticDecoder(ByteView input) : input_(input) {
  for (int i = 0; i < 4; ++i) code_ = (code_ << 8) | nextByte();
}

int ArithmeticDecoder::decode(Probability p1) {
  const std::uint32_t split = splitPoint(low_, high_, p1);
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
  return position_ < input_.size() ? input_[position_++] : 0;
}

}  // namespace xmlpack
