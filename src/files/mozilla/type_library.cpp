#include "files/mozilla/type_library.h"

#include <algorithm>
#include <cstddef>
#include <string_view>

namespace silpack::mozilla {
namespace {

constexpr std::string_view kMagic = std::string_view("XPCOM\nTypeLib\r\n\x1A\x01\x02", 18);
constexpr std::size_t kHeaderSize = 32;
constexpr std::uint8_t kNoAnnotation = 0x80;
constexpr std::size_t kDirectoryStart = kHeaderSize + 1;
constexpr std::size_t kEntryRoom = 40;  // for each interface. Only 28 bytes are in use

// All numbers have their highest byte first.
void put(Bytes& output, std::size_t size, std::size_t value) {
  for (std::size_t i = size; i-- > 0;) output.push_back(static_cast<std::uint8_t>(value >> 8 * i));
}

void put(Bytes& output, std::string_view text) {
  output.insert(output.end(), text.begin(), text.end());
  output.push_back(0);
}

// Reads one thing after the other. Past the end, everything is 0.
class Reader {
 public:
  Reader(ByteView input, std::size_t position) : input_(input), position_(position) {}

  std::uint32_t number(std::size_t size) {
    std::uint32_t value = 0;
    for (; size > 0; --size, ++position_)
      value = value << 8 | (position_ < input_.size() ? input_[position_] : std::uint8_t{0});
    return value;
  }
  std::uint8_t byte() { return static_cast<std::uint8_t>(number(1)); }

  std::string text() {
    std::string result;
    while (const std::uint8_t letter = byte()) result.push_back(static_cast<char>(letter));
    return result;
  }

  bool isPastEnd() const { return position_ > input_.size(); }

 private:
  ByteView input_;
  std::size_t position_;
};

TypeLibrary::Parameter readParameter(Reader& reader) {
  TypeLibrary::Parameter parameter{.flags = reader.byte(), .type = {}};
  std::uint8_t type = kArrayType;
  while ((type & kTypeMask) == kArrayType && !reader.isPastEnd()) {
    type = reader.byte();
    parameter.type.push_back(type);
    for (std::size_t i = typeDetails(type); i > 0; --i) parameter.type.push_back(reader.byte());
  }
  return parameter;
}

}  // namespace

std::optional<TypeLibrary> readTypeLibrary(ByteView input) {
  if (input.size() < kDirectoryStart ||
      !std::equal(kMagic.begin(), kMagic.end(), input.begin(),
                  [](char a, std::uint8_t b) { return static_cast<std::uint8_t>(a) == b; }))
    return std::nullopt;
  TypeLibrary library;
  const std::size_t count = Reader(input, kMagic.size()).number(2);
  const std::size_t pool = kDirectoryStart + count * kEntryRoom;
  Reader entries(input, kDirectoryStart);
  for (std::size_t i = 0; i < count && !entries.isPastEnd(); ++i) {
    TypeLibrary::Interface& interface = library.interfaces.emplace_back();
    for (std::uint8_t& byte : interface.id) byte = entries.byte();
    // Offsets count from 1, and 0 means that there is nothing.
    const std::size_t name = entries.number(4), space = entries.number(4), description = entries.number(4);
    if (name == 0 || space != 0) return std::nullopt;
    interface.name = Reader(input, pool + name - 1).text();
    interface.isDescribed = description != 0;
    if (!interface.isDescribed) continue;

    Reader reader(input, pool + description - 1);
    interface.parent = static_cast<std::uint16_t>(reader.number(2));
    interface.methods.resize(reader.number(2));
    for (TypeLibrary::Method& method : interface.methods) {
      if (reader.isPastEnd()) return std::nullopt;
      method.flags = reader.byte();
      method.name = Reader(input, pool + reader.number(4) - 1).text();
      method.parameters.resize(reader.number(1) + std::size_t{1});
      for (TypeLibrary::Parameter& parameter : method.parameters) parameter = readParameter(reader);
    }
    interface.constants.resize(reader.number(2));
    for (TypeLibrary::Constant& constant : interface.constants) {
      if (reader.isPastEnd()) return std::nullopt;
      constant.name = Reader(input, pool + reader.number(4) - 1).text();
      constant.type = reader.byte();
      constant.value = reader.number(constantSize(constant.type));
    }
    interface.flags = reader.byte();
  }
  if (!std::ranges::equal(writeTypeLibrary(library), input)) return std::nullopt;
  return library;
}

// The file has a header, a directory of all interfaces, and a pool with their names and
// descriptions. A description comes right behind the name of its interface, followed by the names
// of its methods and constants.
Bytes writeTypeLibrary(const TypeLibrary& library) {
  Bytes directory;
  Bytes pool;
  for (const TypeLibrary::Interface& interface : library.interfaces) {
    directory.insert(directory.end(), interface.id.begin(), interface.id.end());
    put(directory, 4, pool.size() + 1);
    put(directory, 4, 0);
    put(pool, interface.name);
    put(directory, 4, interface.isDescribed ? pool.size() + 1 : 0);
    if (!interface.isDescribed) continue;

    std::size_t size = 2 + 2 + 2 + 1;  // of the description
    for (const TypeLibrary::Method& method : interface.methods) {
      size += 1 + 4 + 1;
      for (const TypeLibrary::Parameter& parameter : method.parameters) size += 1 + parameter.type.size();
    }
    for (const TypeLibrary::Constant& constant : interface.constants)
      size += 4 + 1 + constantSize(constant.type);
    std::size_t nextName = pool.size() + size + 1;

    put(pool, 2, interface.parent);
    put(pool, 2, interface.methods.size());
    for (const TypeLibrary::Method& method : interface.methods) {
      put(pool, 1, method.flags);
      put(pool, 4, nextName);
      nextName += method.name.size() + 1;
      put(pool, 1, method.parameters.size() - 1);
      for (const TypeLibrary::Parameter& parameter : method.parameters) {
        put(pool, 1, parameter.flags);
        pool.insert(pool.end(), parameter.type.begin(), parameter.type.end());
      }
    }
    put(pool, 2, interface.constants.size());
    for (const TypeLibrary::Constant& constant : interface.constants) {
      put(pool, 4, nextName);
      nextName += constant.name.size() + 1;
      put(pool, 1, constant.type);
      put(pool, constantSize(constant.type), constant.value);
    }
    put(pool, 1, interface.flags);
    for (const TypeLibrary::Method& method : interface.methods) put(pool, method.name);
    for (const TypeLibrary::Constant& constant : interface.constants) put(pool, constant.name);
  }

  const std::size_t poolStart = kDirectoryStart + library.interfaces.size() * kEntryRoom;
  Bytes output(kMagic.begin(), kMagic.end());
  put(output, 2, library.interfaces.size());
  put(output, 4, poolStart + pool.size());
  put(output, 4, kDirectoryStart + 1);
  put(output, 4, poolStart);
  output.push_back(kNoAnnotation);
  output.insert(output.end(), directory.begin(), directory.end());
  output.resize(poolStart);
  output.insert(output.end(), pool.begin(), pool.end());
  return output;
}

}  // namespace silpack::mozilla
