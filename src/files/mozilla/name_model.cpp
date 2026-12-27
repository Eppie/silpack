#include "files/mozilla/name_model.h"

#include <algorithm>
#include <optional>

#include "core/hash.h"

namespace silpack::mozilla {
namespace {

bool isDigit(std::uint8_t byte) { return byte >= '0' && byte <= '9'; }
bool isUpper(std::uint8_t byte) { return byte >= 'A' && byte <= 'Z'; }

std::uint64_t append(std::uint64_t hash, std::uint8_t byte) { return hashOf({hash, byte}); }

}  // namespace

void NameModel::endPart() {
  parts_ = {part_, parts_[0]};
  part_ = 0;
  ++partNumber_;
}

void NameModel::addToType(std::uint8_t byte) {
  part_ = append(part_, byte);
  if (phase_ == kClass) {
    followsOwner_ = followsOwner_ && letterBefore() == byte;
    name_.owner = append(name_.owner, byte);
    name_.ownerText.push_back(static_cast<char>(byte));
  } else {
    name_.parameters = append(name_.parameters, byte);
  }
}

void NameModel::next(std::uint8_t byte) {
  const std::array<std::uint32_t, 4> hints = {static_cast<std::uint32_t>(phase_ * 256 + lettersLeft_),
                                              1024 + static_cast<std::uint32_t>(part_ >> 54),
                                              2048 + static_cast<std::uint32_t>(previous_[0].owner >> 54),
                                              3072 + static_cast<std::uint32_t>(letterBefore())};
  bytes_.next(byte, hints);
  if (byte == 0) {
    previous_[1] = std::move(previous_[0]);
    previous_[0] = std::move(name_);
    name_ = {};
    phase_ = kMethod;
    count_ = lettersLeft_ = partNumber_ = 0;
    part_ = 0;
    parts_ = {};
    followsOwner_ = true;
    return;
  }

  const std::uint8_t before =
      history_.bytes().size() > 1 ? history_.bytes()[history_.bytes().size() - 2] : std::uint8_t{0};
  name_.whole = append(name_.whole, byte);
  if (phase_ != kMethod && lettersLeft_ == 0 && isDigit(byte)) {
    count_ = count_ * 10 + (byte - '0');
    addToType(byte);
    return;
  }
  if (count_ > 0) {
    // This is the first letter after a number.
    constexpr std::size_t kLongest = 200;
    lettersLeft_ = std::min(count_, kLongest);
    count_ = 0;
  }
  if (lettersLeft_ > 0) {
    addToType(byte);
    if (--lettersLeft_ == 0) {
      endPart();
      phase_ = kParameters;
    }
    return;
  }
  switch (phase_) {
    case kMethod:
      if (byte == '_' && before == '_' && partNumber_ > 0) {
        phase_ = kClass;
        endPart();
        break;
      }
      // Words start with a capital letter.
      if (isUpper(byte) && !isUpper(before)) endPart();
      if (partNumber_ == 0) partNumber_ = 1;
      part_ = append(part_, byte);
      name_.method = append(name_.method, byte);
      break;
    case kClass:
      // There is no class.
      phase_ = kParameters;
      [[fallthrough]];
    default:
      name_.parameters = append(name_.parameters, byte);
      part_ = append(part_, byte);
      // Letters such as P for "pointer to" belong to the type that comes next.
      if (byte != 'P' && byte != 'R' && byte != 'C' && byte != 'U') endPart();
  }
}

std::uint64_t NameModel::letterBefore() const {
  const std::string& text = previous_[0].ownerText;
  return name_.ownerText.size() < text.size() ? static_cast<std::uint8_t>(text[name_.ownerText.size()]) : 0;
}

std::vector<Context> NameModel::contexts() const {
  using Value = std::optional<std::uint64_t>;
  const auto position = [this] { return hashOf({phase_, name_.whole}); };
  const auto soFar = [this] {
    return phase_ == kMethod ? name_.method : phase_ == kClass ? name_.owner : name_.parameters;
  };
  return {
      {"name", [=]() -> Value { return hashOf({position(), 1}); }},
      {"name after method", [=, this]() -> Value { return hashOf({position(), previous_[0].method}); }},
      {"name after class", [=, this]() -> Value { return hashOf({position(), previous_[0].owner}); }},
      {"name after two methods",
       [=, this]() -> Value { return hashOf({position(), previous_[0].method, previous_[1].method}); }},
      {"name after name", [=, this]() -> Value { return hashOf({position(), previous_[0].whole}); }},
      {"part with method",
       [=, this]() -> Value {
         return phase_ == kMethod ? Value() : hashOf({name_.method, soFar(), phase_});
       }},
      {"part with class",
       [=, this]() -> Value {
         return phase_ == kParameters ? hashOf({name_.owner, soFar()})
                                      : hashOf({previous_[0].owner, soFar(), phase_});
       }},
      {"part", [=, this]() -> Value { return hashOf({part_, lettersLeft_, phase_}); }},
      {"part after part", [=, this]() -> Value { return hashOf({part_, parts_[0], phase_}); }},
      {"part after two parts", [=, this]() -> Value { return hashOf({part_, parts_[0], parts_[1]}); }},
      {"part of method", [=, this]() -> Value { return hashOf({part_, partNumber_, name_.method}); }},
      {"class of previous name",
       [=, this]() -> Value {
         return phase_ == kClass ? hashOf({letterBefore(), followsOwner_, name_.method})
                                 : hashOf({phase_, lettersLeft_, history_.lastBytes() & 0xFF});
       }},
      {"class of name before",
       [=, this]() -> Value {
         return phase_ == kClass ? hashOf({name_.owner, previous_[1].owner})
                                 : hashOf({previous_[0].parameters, soFar(), phase_});
       }},
  };
}

std::vector<Aspect> NameModel::aspects() const {
  return {
      {"phase", kPhases * 32, [this] { return phase_ * 32 + std::min<std::size_t>(lettersLeft_, 31); },
       Aspect::Detail::kPosition},
      {"class", 512,
       [this] {
         return phase_ == kClass ? 256 + letterBefore() : std::size_t{0} + followsOwner_ * 2 + phase_;
       },
       Aspect::Detail::kPosition},
      {"part number", kPhases * 16, [this] { return phase_ * 16 + std::min<std::size_t>(partNumber_, 15); },
       Aspect::Detail::kMatch},
  };
}

}  // namespace silpack::mozilla
