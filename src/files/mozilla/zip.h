#pragma once

#include <optional>

#include "core/array.h"
#include "core/bytes.h"
#include "files/mozilla/mozilla_package.h"

namespace silpack::mozilla {

/// Takes a zip apart. Returns nothing unless zip() would give the same bytes again.
std::optional<Array<ZipMember>> unzip(ByteView input);

/// Makes a zip in just the way in which those in `mozilla` were made.
Bytes zip(const Array<ZipMember>& members);

}  // namespace silpack::mozilla
