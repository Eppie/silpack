#include "core/input/tar.h"

#include <algorithm>
#include <numeric>

namespace silpack {
namespace {

constexpr std::size_t kSizeOffset = 124;
constexpr std::size_t kSizeLength = 12;

}  // namespace

std::string_view tarNameField(ByteView header) {
  const auto field = asText(header.first(kTarNameLength));
  return field.substr(0, field.find('\0'));
}

std::string tarMemberName(ByteView header) {
  const auto name = tarNameField(header);
  return std::string(name.substr(name.rfind('/') + 1));
}

std::size_t prepareTarChecksum(std::span<std::uint8_t> header) {
  header = header.first(kTarBlock);
  std::fill_n(header.begin() + kTarChecksumOffset, kTarChecksumLength, std::uint8_t{' '});
  return std::accumulate(header.begin(), header.end(), std::size_t{0});
}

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
    archive.members.push_back({tarMemberName(header), input.subspan(position, blocks * kTarBlock)});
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
