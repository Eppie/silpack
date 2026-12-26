#include "files/xml/value_history.h"

namespace silpack::xml {

void ValueHistory::next(const XmlState& xml, std::uint8_t byte) {
  static const std::uint64_t kSpeaker = hashText("SPEAKER");

  const bool ends = byte == '<' || (xml.insideAttribute() && static_cast<char>(byte) == xml.terminator());
  if (!xml.insideValue() || !ends) return;

  const std::uint64_t value = hashText(xml.value());
  Latest& field = values_[xml.field()];
  field = {.latest = value, .secondLatest = field.latest};
  if (xml.insideAttribute() && byte != '<') lastAttribute_ = xml.value();
  if (xml.insideText() && xml.openElement(0) == kSpeaker) speaker_ = value;
}

}  // namespace silpack::xml
