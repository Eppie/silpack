#pragma once

#include <cstdint>
#include <optional>

#include "context.h"
#include "contexts/xml_state.h"

namespace xmlpack {

/// A context computed from the state of the XML by one of the functions below.
class XmlContext final : public Context {
 public:
  using Function = std::optional<std::uint64_t> (*)(const XmlState&);

  explicit XmlContext(Function function) : function_(function) {}

  std::optional<std::uint64_t> next(std::uint8_t byte) override {
    state_.next(byte);
    return function_(state_);
  }

 private:
  XmlState state_;
  Function function_;
};

namespace xml {

// Structure: which tag comes next?

/// The open element, the previous tag, and everything since the last bracket.
std::optional<std::uint64_t> tagPosition(const XmlState& state);

/// The last few tags, ignoring the values between them.
std::optional<std::uint64_t> tagHistory(const XmlState& state);

/// The next letter of the open element's name. Only has an opinion inside closing tags.
std::optional<std::uint64_t> closingTag(const XmlState& state);

// Values: what goes in this field? No opinion inside tags.

/// The field, the element around it, and the value so far.
std::optional<std::uint64_t> valueInField(const XmlState& state);

// Repeats: the next byte if the value turns out to repeat an earlier one. No opinion
// once the value has strayed from it.

/// ... the previous value of the same field.
std::optional<std::uint64_t> repeatField(const XmlState& state);

/// ... the value just before this one, such as GAMES then GAMES_STARTED.
std::optional<std::uint64_t> repeatPreceding(const XmlState& state);

/// ... the latest of the field's recent values that fits what is written so far.
std::optional<std::uint64_t> repeatRecent(const XmlState& state);

/// ... the same statistic of the same baseball player in the other stats file.
std::optional<std::uint64_t> repeatPlayer(const XmlState& state);

}  // namespace xml
}  // namespace xmlpack
