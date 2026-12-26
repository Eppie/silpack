#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace silpack {

// Decides what a prediction is based on, by boiling everything seen so far down to one
// number. Positions with the same number are treated as the same situation and share
// statistics.
struct Context {
  std::string_view name;
  /// Returns nothing where the context has no opinion.
  std::function<std::optional<std::uint64_t>()> value;
  /// Whether an upper and a lower case letter count as the same prediction.
  bool ignoresCase = false;
};

// A context that has not been tied to a particular input yet. `Input` is whatever class
// holds what is known about the input so far.
template <typename Input>
struct ContextOf {
  std::string_view name;
  std::optional<std::uint64_t> (*value)(const Input& input);
  bool ignoresCase = false;
};

/// Ties contexts to `input`, which must outlive them, and adds them to `contexts`.
template <typename Input>
void bindContexts(std::span<const ContextOf<Input>> unbound, const Input& input,
                  std::vector<Context>& contexts) {
  for (const auto& context : unbound) {
    contexts.push_back(
        {context.name, [&input, value = context.value] { return value(input); }, context.ignoresCase});
  }
}

/// The context for "we have read `soFar` and expect it to become `whole`": the next byte
/// that would take, and how much already agrees, which says how far to trust it. No
/// opinion if `soFar` has already strayed.
std::optional<std::uint64_t> expect(std::string_view whole, std::string_view soFar, char terminator,
                                    std::uint64_t field = 0);

}  // namespace silpack
