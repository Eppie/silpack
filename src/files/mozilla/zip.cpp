#include "files/mozilla/zip.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <initializer_list>
#include <string_view>
#include <utility>

#include "core/deflate/deflate.h"

namespace silpack::mozilla {
namespace {

std::uint32_t crc32(ByteView data) {
  static const std::array<std::uint32_t, 256> kTable = [] {
    std::array<std::uint32_t, 256> table{};
    for (std::uint32_t i = 0; i < 256; ++i) {
      std::uint32_t remainder = i;
      for (int bit = 0; bit < 8; ++bit) remainder = remainder >> 1 ^ (remainder & 1 ? 0xEDB88320u : 0u);
      table[i] = remainder;
    }
    return table;
  }();
  std::uint32_t crc = ~0u;
  for (const std::uint8_t byte : data) crc = crc >> 8 ^ kTable[(crc ^ byte) & 0xFF];
  return ~crc;
}

constexpr std::uint32_t kLocalFileHeaderSignature = 0x04034B50;
constexpr std::uint32_t kCentralDirectoryHeaderSignature = 0x02014B50;
constexpr std::uint32_t kEndOfCentralDirectorySignature = 0x06054B50;
constexpr std::size_t kLocalHeaderSize = 30;
constexpr std::size_t kStored = 0;
constexpr std::size_t kDeflated = 8;

// Every member has two optional fields: a block with times, and one with the owner.
constexpr std::string_view kTimesStart = std::string_view("UT\x09\0\x03", 5);
constexpr std::string_view kOwner = std::string_view("Ux\x04\0\x80\x05\0\0", 8);
constexpr std::size_t kExtraSize = 5 + 8 + 8;
// The directory at the end repeats them in a shorter form.
constexpr std::string_view kDirectoryTimesStart = std::string_view("UT\x05\0\x03", 5);
constexpr std::string_view kDirectoryOwner = std::string_view("Ux\0\0", 4);
constexpr std::size_t kDirectoryExtraSize = 5 + 4 + 4;

constexpr std::size_t kMadeOnUnix = 3 << 8 | 23;
constexpr std::size_t kPlainFileMode = 0100644;

void put(Bytes& output, std::size_t size, std::size_t value) {
  for (; size > 0; --size, value >>= 8) output.push_back(static_cast<std::uint8_t>(value));
}
void put(Bytes& output, std::string_view text) { output.insert(output.end(), text.begin(), text.end()); }

std::uint32_t read(ByteView input, std::size_t offset, std::size_t size) {
  std::uint32_t value = 0;
  while (size-- > 0) value = value << 8 | input[offset + size];
  return value;
}

/// The local time in the format of DOS: the date in the upper half, and seconds in twos.
std::uint32_t dosTime(std::uint32_t seconds, std::uint32_t hoursBehind) {
  using namespace std::chrono;
  const sys_seconds local{std::chrono::seconds{seconds + seconds % 2} - hours{hoursBehind}};
  const auto midnight = floor<days>(local);
  const year_month_day date{midnight};
  const hh_mm_ss time{local - midnight};
  const auto year = static_cast<std::uint32_t>(static_cast<int>(date.year()) - 1980);
  return year << 25 | static_cast<unsigned>(date.month()) << 21 | static_cast<unsigned>(date.day()) << 16 |
         static_cast<std::uint32_t>(time.hours().count()) << 11 |
         static_cast<std::uint32_t>(time.minutes().count()) << 5 |
         static_cast<std::uint32_t>(time.seconds().count()) / 2;
}

// What both headers of a member say in the same way.
void putSharedFields(Bytes& output, const ZipMember& member, std::size_t compressedSize) {
  put(output, 2, member.deflated ? 20 : 10);  // the version of the format that is needed
  put(output, 2, 0);
  put(output, 2, member.deflated ? kDeflated : kStored);
  put(output, 4, dosTime(member.modified, member.hoursBehind));
  put(output, 4, crc32(member.file.contents));
  put(output, 4, compressedSize);
  put(output, 4, member.file.contents.size());
  put(output, 2, member.file.name.size());
}

Bytes compressed(const ZipMember& member) {
  if (!member.deflated) return member.file.contents;
  auto lengths = member.blockLengths;
  lengths.push_back(~std::size_t{0});  // the last block has the rest
  return rfc1951::encodeBlocks({member.file.contents, std::move(lengths)});
}

/// Reads the member at the start of `input`, and removes it.
std::optional<ZipMember> readMember(ByteView& input) {
  const std::size_t compressedSize = read(input, 18, 4);
  const std::size_t nameSize = read(input, 26, 2);
  const std::size_t headerSize = kLocalHeaderSize + nameSize + kExtraSize;
  if (compressedSize > input.size() || headerSize > input.size() - compressedSize) return std::nullopt;

  ZipMember member;
  const ByteView name = input.subspan(kLocalHeaderSize, nameSize);
  member.file.name.assign(name.begin(), name.end());
  member.modified = read(input, kLocalHeaderSize + nameSize + kTimesStart.size(), 4);
  member.accessed = read(input, kLocalHeaderSize + nameSize + kTimesStart.size() + 4, 4);
  while (member.hoursBehind < 24 && dosTime(member.modified, member.hoursBehind) != read(input, 10, 4)) {
    ++member.hoursBehind;
  }
  member.deflated = read(input, 8, 2) == kDeflated;
  const ByteView data = input.subspan(headerSize, compressedSize);
  if (member.deflated) {
    auto inflated = rfc1951::decodeBlocks(data);
    if (!inflated) return std::nullopt;
    member.file.setContents(inflated->contents);
    member.blockLengths = std::move(inflated->blockLengths);
    member.blockLengths.pop_back();
  } else {
    member.file.setContents(data);
  }
  input = input.subspan(headerSize + compressedSize);
  return member;
}

}  // namespace

std::optional<std::vector<ZipMember>> unzip(ByteView input) {
  std::vector<ZipMember> members;
  ByteView rest = input;
  const auto startsWith = [&](std::uint32_t magic) {
    return rest.size() >= kLocalHeaderSize && read(rest, 0, 4) == magic;
  };
  while (startsWith(kLocalFileHeaderSignature)) {
    auto member = readMember(rest);
    if (!member) return std::nullopt;
    members.push_back(std::move(*member));
  }
  for (ZipMember& member : members) {
    const auto entrySize = 46 + member.file.name.size() + kDirectoryExtraSize;
    if (rest.size() < entrySize || !startsWith(kCentralDirectoryHeaderSignature)) return std::nullopt;
    member.markedAsText = read(rest, 36, 1) == 1;
    rest = rest.subspan(entrySize);
  }
  // Everything that is not kept, or not even looked at, has to be what zip() makes up.
  if (members.empty() || !std::ranges::equal(zip(members), input)) return std::nullopt;
  return members;
}

Bytes zip(const std::vector<ZipMember>& members) {
  Bytes output;
  Bytes directory;
  for (const ZipMember& member : members) {
    const std::size_t offset = output.size();
    const Bytes data = compressed(member);

    put(output, 4, kLocalFileHeaderSignature);
    putSharedFields(output, member, data.size());
    put(output, 2, kExtraSize);
    put(output, member.file.name);
    put(output, kTimesStart);
    put(output, 4, member.modified);
    put(output, 4, member.accessed);
    put(output, kOwner);
    output.insert(output.end(), data.begin(), data.end());

    put(directory, 4, kCentralDirectoryHeaderSignature);
    put(directory, 2, kMadeOnUnix);
    putSharedFields(directory, member, data.size());
    put(directory, 2, kDirectoryExtraSize);
    put(directory, 4, 0);  // no comment, on the first disk
    put(directory, 2, member.markedAsText ? 1 : 0);
    put(directory, 4, kPlainFileMode << 16);
    put(directory, 4, offset);
    put(directory, member.file.name);
    put(directory, kDirectoryTimesStart);
    put(directory, 4, member.modified);
    put(directory, kDirectoryOwner);
  }
  const std::size_t directoryStart = output.size();
  output.insert(output.end(), directory.begin(), directory.end());
  put(output, 4, kEndOfCentralDirectorySignature);
  put(output, 4, 0);  // the only disk
  put(output, 2, members.size());
  put(output, 2, members.size());
  put(output, 4, directory.size());
  put(output, 4, directoryStart);
  put(output, 2, 0);  // no comment
  return output;
}

}  // namespace silpack::mozilla
