#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "core/bytes.h"

namespace silpack::mozilla {

// The interfaces of a component, in the format XPT of Mozilla. It tells scripts which methods they
// can call. The file repeats where every name and description starts, which follows from the rest.
struct TypeLibrary {
  using Id = std::array<std::uint8_t, 16>;

  struct Parameter {
    std::uint8_t flags = 0;
    /// The kind of type, and what else there is to know: the number of an interface, for example.
    Bytes type;
  };
  struct Method {
    std::uint8_t flags = 0;
    std::string name;
    std::vector<Parameter> parameters;  // the last one is the result
  };
  struct Constant {
    std::string name;
    std::uint8_t type = 0;
    std::uint32_t value = 0;
  };
  struct Interface {
    Id id{};
    std::string name;
    bool isDescribed = false;  // if not, it is only mentioned, and the following is left empty
    std::uint16_t parent = 0;
    std::vector<Method> methods;
    std::vector<Constant> constants;
    std::uint8_t flags = 0;
  };

  std::vector<Interface> interfaces;
};

// Flags of methods and parameters.
constexpr std::uint8_t kIsGetter = 0x80;
constexpr std::uint8_t kIsSetter = 0x40;
constexpr std::uint8_t kIsOutput = 0x40;

// Types with more than one byte. The flags are in the upper three bits.
constexpr std::uint8_t kTypeMask = 0x1F;
constexpr std::uint8_t kInterfaceType = 18;
constexpr std::uint8_t kInterfaceByIdType = 19;
constexpr std::uint8_t kArrayType = 20;
constexpr std::uint8_t kSizedStringType = 21;
constexpr std::uint8_t kSizedWideStringType = 22;

/// How many bytes follow the first one of a type. An array is followed by another type.
constexpr std::size_t typeDetails(std::uint8_t type) {
  switch (type & kTypeMask) {
    case kInterfaceType:
    case kArrayType:
    case kSizedStringType:
    case kSizedWideStringType: return 2;
    case kInterfaceByIdType: return 1;
    default: return 0;
  }
}

/// How many bytes a constant has.
constexpr std::size_t constantSize(std::uint8_t type) {
  constexpr std::uint8_t kInt32 = 2, kUnsignedInt32 = 6;
  return (type & kTypeMask) == kInt32 || (type & kTypeMask) == kUnsignedInt32 ? 4 : 2;
}

/// Returns nothing unless writeTypeLibrary() would give the same bytes again.
std::optional<TypeLibrary> readTypeLibrary(ByteView input);
Bytes writeTypeLibrary(const TypeLibrary& library);

}  // namespace silpack::mozilla
