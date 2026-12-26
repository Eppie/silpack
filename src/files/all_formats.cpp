#include "files/all_formats.h"

#include <array>

#include "files/nci/nci_format.h"
#include "files/osdb/osdb_format.h"
#include "files/samba/samba_format.h"
#include "files/sao/sao_format.h"
#include "files/xml/xml_format.h"

namespace silpack {

FormatList allFormats() {
  static const xml::XmlFormat kXml;
  static const nci::NciFormat kNci;
  static const sao::SaoFormat kSao;
  static const osdb::OsdbFormat kOsdb;
  static const samba::SambaFormat kSamba;
  static const std::array<const FileFormat*, 5> kFormats = {&kXml, &kNci, &kSao, &kOsdb, &kSamba};
  return kFormats;
}

}  // namespace silpack
