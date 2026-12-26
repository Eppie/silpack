#include "files/xml/tpc_state.h"

#include "core/hash.h"

namespace silpack::xml {

void TpcState::next(const XmlState& xml, std::uint8_t byte) {
  static const std::uint64_t kOrder = hashText("O");
  static const std::uint64_t kLine = hashText("Line");

  if (byte == '<') expected_ = nullptr;
  if (byte != '>' || !xml.insideText()) {
    textSoFar_ += static_cast<char>(byte);
    return;
  }

  textSoFar_.clear();
  const std::uint64_t tag = xml.recentTag(0);
  if (tag == kOrder) {
    ++order_;
    linesSeen_ = 0;
  }
  if (tag == kLine) ++linesSeen_;
  if (tag == xml.openElement(0)) {  // an opening tag
    const std::uint64_t key = TpcData::key(xml.openElement(1), tag);
    expected_ = data_.value(key, timesSeen_[key]);
    if (expected_) ++timesSeen_[key];
  }
}

}  // namespace silpack::xml
