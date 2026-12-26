#pragma once

#include <optional>

#include "bytes.h"

// Reversible rearrangements applied to the input before entropy coding, to make it
// easier to predict.
namespace xmlpack {

/// Moves the files inside the tar into the order that compresses best. Returns nothing
/// if the input is not the Silesia `xml` tar.
std::optional<Bytes> reorderMembers(ByteView tar);

/// Inverse of reorderMembers().
Bytes restoreMemberOrder(ByteView tar);

}  // namespace xmlpack
