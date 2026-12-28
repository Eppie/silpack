#pragma once

#include "core/codec.h"

namespace silpack {

namespace dickens { extern const FileFormat kFormat; }
namespace mozilla { extern const FileFormat kFormat; }
namespace mr { extern const FileFormat kFormat; }
namespace nci { extern const FileFormat kFormat; }
namespace ooffice { extern const FileFormat kFormat; }
namespace osdb { extern const FileFormat kFormat; }
namespace reymont { extern const FileFormat kFormat; }
namespace samba { extern const FileFormat kFormat; }
namespace sao { extern const FileFormat kFormat; }
namespace webster { extern const FileFormat kFormat; }
namespace xml { extern const FileFormat kFormat; }
namespace xray { extern const FileFormat kFormat; }

/// Every file that has a format of its own.
FormatList allFormats();

}  // namespace silpack
