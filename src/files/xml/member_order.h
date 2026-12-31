#pragma once

#include <optional>

#include "core/bytes.h"

// The order of the files inside the tar. Reordering them makes them easier to predict.
namespace silpack::xml {

/// Recognizes the 21 original XML members and puts them in coding order.
std::optional<Bytes> reorderMembers(ByteView tar);

/// Inverse of reorderMembers().
Bytes restoreMemberOrder(ByteView tar);

/// Replace exact player projections with a marker. Return the number of
/// whole tar blocks removed, or zero if the transformation does not apply.
std::size_t compactPlayers(Bytes& tar);
void expandPlayers(Bytes& tar, std::size_t blocks);

/// Shorten empty pairs in the typed assembly trees and redundant end tags
/// in the first baseball document. Regenerate orders in the TPC sample.
/// Expand these before restoring the second baseball document.
/// One flag per member indicates that the change was reversible and useful.
inline constexpr unsigned kMemberFlags = 5;
unsigned compactLeaves(Bytes& tar);
void expandLeaves(Bytes& tar, unsigned mask, std::size_t limit);

}  // namespace silpack::xml
