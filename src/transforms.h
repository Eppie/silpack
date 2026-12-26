#pragma once

#include "tar.h"

// Reversible rearrangements applied to the members before entropy coding, to make
// them easier to predict. Each has an exact inverse that the decompressor runs.
//
// NOT IMPLEMENTED: declarations only. See "Planned stages" in README.md.
namespace xmlpack {

/// Moves similar members next to each other (tal1-3, pcc1-3, stats1-2, play1-3, ...).
void reorderMembers(TarArchive& archive);

/// Inverse of reorderMembers().
void restoreMemberOrder(TarArchive& archive);

/// Rewrites one member's content into a form that is easier to predict.
void preprocessMember(TarMember& member);

/// Inverse of preprocessMember().
void undoPreprocessMember(TarMember& member);

}  // namespace xmlpack
