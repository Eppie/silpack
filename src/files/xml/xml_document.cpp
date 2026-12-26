#include "files/xml/xml_document.h"

namespace silpack::xml {

void XmlDocument::next(std::uint8_t byte) {
  values_.next(xml_, byte);
  xml_.next(byte);
  tar_.next(byte);
  words_.next(xml_.insideText(), byte);
  player_.next(xml_, byte);
  tpc_.next(xml_, byte);
}

XmlDocument::Part XmlDocument::part() const {
  if (!tar_.insideContent()) return Part::kTarStructure;
  if (xml_.insideText()) return Part::kText;
  return xml_.insideAttribute() ? Part::kAttribute : Part::kTag;
}

}  // namespace silpack::xml
