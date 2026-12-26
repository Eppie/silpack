#pragma once

#include "core/bytes.h"

// The order of the files inside the tar. Reordering them makes them easier to predict.
namespace silpack::xml {

/// Whether the input is a tar of the 21 files in the order they have in `xml`.
bool hasOriginalOrder(ByteView input);

/// Moves the files into the order that compresses best. hasOriginalOrder() must be true.
Bytes reorderMembers(ByteView tar);

/// Inverse of reorderMembers().
Bytes restoreMemberOrder(ByteView tar);

}  // namespace silpack::xml
