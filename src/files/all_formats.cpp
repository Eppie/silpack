#include "files/all_formats.h"

#include <array>

#include "files/nci/nci_format.h"
#include "files/osdb/osdb_format.h"
#include "files/samba/samba_format.h"
#include "files/sao/sao_format.h"
#include "files/xml/xml_format.h"
#include "files/xray/xray_format.h"

namespace silpack {

FormatList allFormats() {
  static const xml::XmlFormat kXml;
  static const nci::NciFormat kNci;
  static const sao::SaoFormat kSao;
  static const osdb::OsdbFormat kOsdb;
  static const samba::SambaFormat kSamba;
  static const xray::XrayFormat kXray;
  static const std::array<const FileFormat*, 6> kFormats = {&kXml, &kNci, &kSao, &kOsdb, &kSamba, &kXray};
  return kFormats;
}

}  // namespace silpack
