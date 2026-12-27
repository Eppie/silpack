#include "files/all_formats.h"

#include <array>

#include "files/dickens/dickens_format.h"
#include "files/mozilla/mozilla_format.h"
#include "files/mr/mr_format.h"
#include "files/nci/nci_format.h"
#include "files/ooffice/ooffice_format.h"
#include "files/osdb/osdb_format.h"
#include "files/reymont/reymont_format.h"
#include "files/samba/samba_format.h"
#include "files/sao/sao_format.h"
#include "files/webster/webster_format.h"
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
  static const mr::MrFormat kMr;
  static const ooffice::OofficeFormat kOoffice;
  static const mozilla::MozillaFormat kMozilla;
  static const reymont::ReymontFormat kReymont;
  static const webster::WebsterFormat kWebster;
  static const dickens::DickensFormat kDickens;
  static const std::array<const FileFormat*, 12> kFormats = {
      &kXml,     &kNci,     &kSao,      &kOsdb,     &kSamba,   &kXray, &kMr,
      &kOoffice, &kMozilla, &kReymont, &kWebster, &kDickens};
  return kFormats;
}

}  // namespace silpack
