#include "core/input/tar.h"

#include <algorithm>

namespace silpack {
namespace {

constexpr std::size_t kNameLength = 100;
constexpr std::size_t kSizeOffset = 124;
constexpr std::size_t kSizeLength = 12;

std::string memberName(ByteView header) {
  const auto field = header.first(kNameLength);
  std::string name(field.begin(), std::find(field.begin(), field.end(), 0));
  return name.substr(name.rfind('/') + 1);
}

}  // namespace

std::size_t tarContentSize(ByteView header) {
  std::size_t size = 0;
  for (const std::uint8_t digit : header.subspan(kSizeOffset, kSizeLength)) {
    if (digit >= '0' && digit <= '7') size = size * 8 + (digit - '0');
  }
  return size;
}

std::optional<TarArchive> parseTar(ByteView input) {
  TarArchive archive;
  std::size_t position = 0;
  while (position + kTarBlock <= input.size() && input[position] != 0) {
    const ByteView header = input.subspan(position, kTarBlock);
    const std::size_t blocks = 1 + (tarContentSize(header) + kTarBlock - 1) / kTarBlock;
    if (blocks > (input.size() - position) / kTarBlock) return std::nullopt;
    archive.members.push_back({memberName(header), input.subspan(position, blocks * kTarBlock)});
    position += blocks * kTarBlock;
  }
  archive.rest = input.subspan(position);
  return archive;
}

Bytes buildTar(const TarArchive& archive) {
  Bytes output;
  for (const auto& member : archive.members) {
    output.insert(output.end(), member.bytes.begin(), member.bytes.end());
  }
  output.insert(output.end(), archive.rest.begin(), archive.rest.end());
  return output;
}

}  // namespace silpack
