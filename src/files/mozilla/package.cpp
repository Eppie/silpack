#include "files/mozilla/package.h"

#include <algorithm>
#include <array>
#include <numeric>
#include <string_view>
#include <tuple>
#include <utility>

#include "core/input/tar.h"
#include "files/mozilla/object_parts.h"
#include "files/mozilla/zip.h"

namespace silpack::mozilla {
namespace {

constexpr std::size_t kNameLength = 100;

// The offsets of the fields in a tar header.
enum Offset : std::size_t {
  kMode = 100,
  kUser = 108,
  kSize = 124,
  kModified = 136,
  kChecksum = 148,
  kType = 156
};
constexpr std::string_view kUserFields = std::string_view("  2600 \0     0 \0", 16);
constexpr std::size_t kMagicOffset = 257;
constexpr std::string_view kMagicFields = std::string_view("ustar  \0pcs\0", 12);
constexpr std::size_t kGroupNameOffset = 297;
constexpr std::string_view kGroupName = "system";

/// Writes an octal number the way this tar does: padded with spaces, and followed by one.
void putOctal(Bytes& header, std::size_t offset, std::size_t digits, std::size_t value) {
  std::fill_n(header.begin() + static_cast<std::ptrdiff_t>(offset), digits, ' ');
  header[offset + digits] = ' ';
  for (std::size_t i = offset + digits; i-- > offset;) {
    header[i] = static_cast<std::uint8_t>('0' + value % 8);
    value /= 8;
    if (value == 0) break;
  }
}

std::size_t readOctal(ByteView header, std::size_t offset, std::size_t digits) {
  std::size_t value = 0;
  for (const std::uint8_t digit : header.subspan(offset, digits)) {
    if (digit >= '0' && digit <= '7') value = value * 8 + (digit - '0');
  }
  return value;
}

void put(Bytes& header, std::size_t offset, std::string_view text) {
  std::copy(text.begin(), text.end(), header.begin() + static_cast<std::ptrdiff_t>(offset));
}

Bytes makeHeader(const TarEntry& entry, std::size_t size) {
  Bytes header(kTarBlock);
  put(header, 0, entry.file.name);
  putOctal(header, kMode, 6, entry.mode);
  put(header, kUser, kUserFields);
  putOctal(header, kSize, 11, size);
  putOctal(header, kModified, 11, entry.modified);
  header[kType] = entry.isFolder ? '5' : '0';
  put(header, kMagicOffset, kMagicFields);
  put(header, kGroupNameOffset, kGroupName);

  // The checksum counts itself as spaces.
  put(header, kChecksum, "        ");
  const std::size_t sum = std::accumulate(header.begin(), header.end(), std::size_t{0});
  putOctal(header, kChecksum, 6, sum);
  header[kChecksum + 6] = 0;
  header[kChecksum + 7] = ' ';
  return header;
}

std::size_t padding(std::size_t size) { return (kTarBlock - size % kTarBlock) % kTarBlock; }

bool startsWith(ByteView bytes, ByteView prefix) {
  return bytes.size() >= prefix.size() && std::equal(prefix.begin(), prefix.end(), bytes.begin());
}

}  // namespace

std::string File::extension() const {
  const std::size_t dot = name.rfind('.');
  return dot == std::string::npos || name.find('/', dot) != std::string::npos ? "" : name.substr(dot + 1);
}

void File::setContents(ByteView bytes) {
  static constexpr std::array<std::uint8_t, 4> kPictureMagic = {'G', 'I', 'F', '8'};
  kind = isObject(bytes)                              ? Kind::kObject
         : startsWith(bytes, kPictureMagic)           ? Kind::kPicture
         : std::ranges::find(bytes, 0) == bytes.end() ? Kind::kText
                                                      : Kind::kOther;
  contents.assign(bytes.begin(), bytes.end());
}

std::vector<File*> Package::filesOf(Kind kind) {
  std::vector<File*> files;
  const auto add = [&](File& file) {
    if (file.kind == kind) files.push_back(&file);
  };
  for (TarEntry& entry : entries) {
    if (entry.isZip) {
      for (ZipMember& member : entry.members) add(member.file);
    } else if (!entry.isFolder) {
      add(entry.file);
    }
  }
  if (kind == Kind::kObject) return files;
  std::ranges::stable_sort(files, {}, [](const File* file) { return file->extension(); });
  return files;
}

std::optional<Package> unpack(ByteView input) {
  const auto archive = parseTar(input);
  if (!archive || std::ranges::any_of(archive->rest, [](std::uint8_t byte) { return byte != 0; }))
    return std::nullopt;

  Package package{.entries = {}, .zerosAtEnd = archive->rest.size()};
  for (const TarMember& member : archive->members) {
    const ByteView header = member.bytes.first(kTarBlock);
    const auto contents = member.bytes.subspan(kTarBlock, tarContentSize(header));
    TarEntry entry;
    const auto name = header.first(kNameLength);
    entry.file.name.assign(name.begin(), std::ranges::find(name, 0));
    entry.mode = static_cast<std::uint32_t>(readOctal(header, kMode, 6));
    entry.modified = static_cast<std::uint32_t>(readOctal(header, kModified, 11));
    entry.isFolder = header[kType] == '5';
    if (!std::ranges::equal(makeHeader(entry, contents.size()), header)) return std::nullopt;
    if (entry.isFolder && !contents.empty()) return std::nullopt;
    if (std::ranges::any_of(member.bytes.subspan(kTarBlock + contents.size()),
                            [](std::uint8_t b) { return b != 0; }))
      return std::nullopt;

    if (auto members = unzip(contents)) {
      entry.isZip = true;
      entry.members = std::move(*members);
    } else {
      entry.file.setContents(contents);
    }
    package.entries.push_back(std::move(entry));
  }
  return package;
}

Bytes pack(const Package& package) {
  Bytes output;
  for (const TarEntry& entry : package.entries) {
    const Bytes zipped = entry.isZip ? zip(entry.members) : Bytes{};
    const Bytes& contents = entry.isZip ? zipped : entry.file.contents;
    const Bytes header = makeHeader(entry, contents.size());
    output.insert(output.end(), header.begin(), header.end());
    output.insert(output.end(), contents.begin(), contents.end());
    output.insert(output.end(), padding(contents.size()), 0);
  }
  output.insert(output.end(), package.zerosAtEnd, 0);
  return output;
}

}  // namespace silpack::mozilla
