#include "files/all_formats.h"

#include <array>

#include "files/xml/xml_format.h"

namespace silpack {

FormatList allFormats() {
  static const xml::XmlFormat kXml;
  static const std::array<const FileFormat*, 1> kFormats = {&kXml};
  return kFormats;
}

}  // namespace silpack
