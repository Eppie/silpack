#pragma once

#include <optional>

#include "core/bytes.h"

// The order of the files inside the tar. Reordering them makes them easier to predict.
namespace silpack::xml {

/// Recognizes the 21 original XML members and puts them in coding order.
std::optional<Bytes> reorderMembers(ByteView tar);

/// Inverse of reorderMembers().
Bytes restoreMemberOrder(ByteView tar);

}  // namespace silpack::xml
