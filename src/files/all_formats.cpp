#include "files/all_formats.h"

#include <array>

#include "files/nci/nci_format.h"
#include "files/xml/xml_format.h"

namespace silpack {

FormatList allFormats() {
  static const xml::XmlFormat kXml;
  static const nci::NciFormat kNci;
  static const std::array<const FileFormat*, 2> kFormats = {&kXml, &kNci};
  return kFormats;
}

}  // namespace silpack
