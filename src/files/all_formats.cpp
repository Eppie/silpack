#include "files/all_formats.h"

#include <array>

#include "files/nci/nci_format.h"
#include "files/sao/sao_format.h"
#include "files/xml/xml_format.h"
#include "files/xray/xray_format.h"

namespace silpack {

FormatList allFormats() {
  static const xml::XmlFormat kXml;
  static const nci::NciFormat kNci;
  static const sao::SaoFormat kSao;
  static const xray::XrayFormat kXray;
  static const std::array<const FileFormat*, 4> kFormats = {&kXml, &kNci, &kSao, &kXray};
  return kFormats;
}

}  // namespace silpack
