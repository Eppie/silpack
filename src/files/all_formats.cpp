#include "files/all_formats.h"

#include <array>

namespace silpack {

FormatList allFormats() {
  // The order determines both recognition priority and the on-disk format ID.
  static const std::array formats = {xml::kFormat,     nci::kFormat,     sao::kFormat,     osdb::kFormat,
                                     samba::kFormat,   xray::kFormat,    mr::kFormat,      ooffice::kFormat,
                                     mozilla::kFormat, reymont::kFormat, webster::kFormat, dickens::kFormat};
  return formats;
}

}  // namespace silpack
