#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

#include "document/document.h"

namespace xmlpack {

// Decides what a prediction is based on, by boiling everything seen so far down to one
// number. Positions with the same number are treated as the same situation and share
// statistics.
struct Context {
  std::string_view name;
  /// Returns nothing where the context has no opinion.
  std::optional<std::uint64_t> (*value)(const Document& document);
  /// Whether an upper and a lower case letter count as the same prediction.
  bool ignoresCase = false;
};

/// The last few bytes, whatever they mean. In order: longer contexts come later.
std::span<const Context> lastBytesContexts();
/// Parts of the last few bytes, columns, and what followed the same bytes before.
std::span<const Context> patternContexts();
/// Tags, and the values of fields.
std::span<const Context> xmlContexts();
/// English text.
std::span<const Context> wordContexts();
/// Particular files: the baseball statistics, the TPC data, and the tar around them.
std::span<const Context> dataContexts();

/// The context for "we have read `soFar` and expect it to become `whole`": the next byte
/// that would take, and how much already agrees, which says how far to trust it. No
/// opinion if `soFar` has already strayed.
std::optional<std::uint64_t> expect(std::string_view whole, std::string_view soFar, char terminator,
                                    std::uint64_t field = 0);

}  // namespace xmlpack
