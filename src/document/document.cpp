#include "document/document.h"

#include <algorithm>
#include <cctype>

namespace xmlpack {

void Document::next(std::uint8_t byte) {
  followers_.next(lastBytes_, byte);
  values_.next(xml_, byte);
  xml_.next(byte);
  tar_.next(byte);
  words_.next(xml_, byte);
  player_.next(xml_, byte);
  tpc_.next(xml_, byte);

  bytes_.push_back(byte);
  lastBytes_ = lastBytes_ << 8 | byte;
  if (byte == '\n') previousColumn_ = column_;
  column_ = byte == '\n' ? 0 : column_ + 1;
  updateTokens(byte);
}

void Document::updateTokens(std::uint8_t byte) {
  if (byte >= 128 || std::isalnum(byte) || byte == '_') {
    tokens_[0] = hashOf({tokens_[0], byte | 0x20u});
  } else if (tokens_[0] != 0) {
    tokens_ = {0, tokens_[0], tokens_[1]};
  }
}

Document::Part Document::part() const {
  if (!tar_.insideContent()) return Part::kTarStructure;
  if (xml_.insideText()) return Part::kText;
  return xml_.insideAttribute() ? Part::kAttribute : Part::kTag;
}

std::uint64_t Document::hashOfEnd(const Bytes& bytes, std::size_t count) {
  std::uint64_t hash = 0;
  for (std::size_t i = 1; i <= std::min(count, bytes.size()); ++i) hash = hashOf({hash, bytes[bytes.size() - i]});
  return hash;
}

}  // namespace xmlpack
