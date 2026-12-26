#include "core/input/history.h"

#include <algorithm>
#include <cctype>

#include "core/hash.h"

namespace silpack {

void History::next(std::uint8_t byte) {
  followers_.next(lastBytes_, byte);
  bytes_.push_back(byte);
  lastBytes_ = lastBytes_ << 8 | byte;
  if (byte == '\n') previousColumn_ = column_;
  column_ = byte == '\n' ? 0 : column_ + 1;
  updateTokens(byte);
}

void History::updateTokens(std::uint8_t byte) {
  if (byte >= 128 || std::isalnum(byte) || byte == '_') {
    tokens_[0] = hashOf({tokens_[0], byte | 0x20u});
  } else if (tokens_[0] != 0) {
    tokens_ = {0, tokens_[0], tokens_[1]};
  }
}

std::uint64_t History::hashOfEnd(const Bytes& bytes, std::size_t count) {
  std::uint64_t hash = 0;
  for (std::size_t i = 1; i <= std::min(count, bytes.size()); ++i)
    hash = hashOf({hash, bytes[bytes.size() - i]});
  return hash;
}

}  // namespace silpack
