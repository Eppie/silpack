#include "contexts/xml_context.h"

#include <algorithm>
#include <string_view>

namespace xmlpack::xml {
namespace {

// The context for "we have written `value` and expect it to become `whole`": the next
// byte that would take, and how much already agrees, which says how far to trust it. No
// opinion if `value` has already strayed.
std::optional<std::uint64_t> expect(std::string_view whole, std::string_view value,
                                    char terminator, std::uint64_t field) {
  if (!whole.starts_with(value)) return std::nullopt;
  const char next = value.size() < whole.size() ? whole[value.size()] : terminator;
  constexpr std::size_t kMaxAgreement = 4;
  return hashOf({field, static_cast<std::uint8_t>(next), std::min(value.size(), kMaxAgreement)});
}

}  // namespace

std::optional<std::uint64_t> tagPosition(const XmlState& state) {
  return hashOf({state.openElement(0), state.recentTag(0), state.sinceBracket()});
}

std::optional<std::uint64_t> tagHistory(const XmlState& state) {
  std::uint64_t hash = state.sinceBracket();
  for (std::size_t age = 0; age < XmlState::kRecentTags; ++age) {
    hash = hashOf({hash, state.recentTag(age)});
  }
  return hash;
}

std::optional<std::uint64_t> closingTag(const XmlState& state) {
  const auto name = state.closingName();
  if (!name) return std::nullopt;
  return expect(state.openElementName(), *name, '>', 0);
}

std::optional<std::uint64_t> valueInField(const XmlState& state) {
  if (!state.insideValue()) return std::nullopt;
  const std::uint64_t parent = state.openElement(state.insideAttribute() ? 0 : 1);
  return hashOf({state.field(), parent, state.valueHash()});
}

std::optional<std::uint64_t> repeatField(const XmlState& state) {
  if (!state.insideValue() || state.earlierValues().empty()) return std::nullopt;
  return expect(state.earlierValues().front(), state.value(), state.terminator(), state.field());
}

std::optional<std::uint64_t> repeatPreceding(const XmlState& state) {
  if (!state.insideValue()) return std::nullopt;
  return expect(state.precedingValue(), state.value(), state.terminator(), state.field());
}

std::optional<std::uint64_t> repeatRecent(const XmlState& state) {
  if (!state.insideValue()) return std::nullopt;
  for (const auto& earlier : state.earlierValues()) {
    const auto context = expect(earlier, state.value(), state.terminator(), state.field());
    if (context) return context;
  }
  return std::nullopt;
}

std::optional<std::uint64_t> repeatPlayer(const XmlState& state) {
  const std::string* earlier = state.samePlayerValue();
  if (!earlier) return std::nullopt;
  return expect(*earlier, trimmed(state.value()), state.terminator(), 0);
}

}  // namespace xmlpack::xml
