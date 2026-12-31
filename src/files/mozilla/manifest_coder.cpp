#include "files/mozilla/manifest_coder.h"

#include <algorithm>
#include <limits>
#include <stdexcept>

#include "core/array.h"
#include "core/hash.h"
#include "core/input/tar.h"
#include "files/mozilla/ecoff_layout.h"

namespace silpack::mozilla {

namespace {

constexpr std::uint64_t kMaxTarSize = (std::uint64_t{1} << 33) - 1;  // eleven octal digits

// zip.cpp writes a local header, a directory record and two copies of each
// name. The end record is shared by the entire ZIP.
constexpr std::size_t kZipHeaders = (30 + 21) + (46 + 13);
constexpr std::size_t kZipEnd = 22;
constexpr std::size_t kZipShort = std::numeric_limits<std::uint16_t>::max();
constexpr std::size_t kZipLong = std::numeric_limits<std::uint32_t>::max();

void consume(std::size_t& left, std::size_t count) {
  if (count > left) throw std::runtime_error("Mozilla manifest exceeds declared size");
  left -= count;
}

template <typename Record>
void resizeRecords(Array<Record>& records, std::size_t count, std::size_t& left) {
  if (count > left / sizeof(Record)) throw std::runtime_error("Mozilla manifest too large");
  left -= count * sizeof(Record);
  records.resize(count);
}

}  // namespace

void ManifestCoder::code(MozillaPackage& package, std::size_t tarSize) {
  expandedLeft_ = coder_.limit();
  metadataLeft_ = coder_.limit();
  hasDeflate_ = false;
  package.zerosAtEnd = codeNumber(package.zerosAtEnd, 1, tarSize);
  tarLeft_ = tarSize - package.zerosAtEnd;
  if (tarLeft_ % kTarBlock != 0) throw std::runtime_error("misaligned Mozilla tar entries");
  const auto count = codeNumber(package.entries.size(), 1, tarLeft_ / kTarBlock);
  tarLeft_ -= count * kTarBlock;
  resizeRecords(package.entries, count, metadataLeft_);
  for (TarEntry& entry : package.entries) codeEntry(entry);
  // DEFLATE sizes are known only after reconstructing the ZIP.
  if (!hasDeflate_ && tarLeft_) throw std::runtime_error("incomplete Mozilla manifest");
}

void ManifestCoder::codeEntry(TarEntry& entry) {
  codeName(entry.file.name, kTarNameLength);
  if (entry.file.name.empty()) throw std::runtime_error("empty Mozilla tar name");
  const std::uint32_t type =
      coder_.code(flags_, entry.isFolder * 2u + entry.isZip, {0, hashText(entry.file.extension())});
  if (type > 2) throw std::runtime_error("invalid Mozilla tar flags");
  entry.isFolder = type == 2;
  entry.isZip = type == 1;
  entry.mode = static_cast<std::uint32_t>(codeNumber(entry.mode, 2 + type, 0777777));
  codeTime(entry.modified, entryModified_, 8);
  if (entry.isZip) {
    consume(tarLeft_, kZipEnd);
    const auto count = codeNumber(entry.members.size(), 9, std::min(kZipShort, tarLeft_ / kZipHeaders));
    if (!count) throw std::runtime_error("empty Mozilla ZIP");
    tarLeft_ -= count * kZipHeaders;
    resizeRecords(entry.members, count, metadataLeft_);
    for (ZipMember& member : entry.members) codeMember(member);
  } else if (!entry.isFolder) {
    const auto limit = std::min<std::uint64_t>(tarLeft_, kMaxTarSize);
    const auto size = codeFileSize(entry.file, static_cast<std::size_t>(limit));
    tarLeft_ -= size;
    entry.file.contents.resize(size);
  }
  // The next header starts at a block boundary, including after a ZIP.
  tarLeft_ -= tarLeft_ % kTarBlock;
}

void ManifestCoder::codeMember(ZipMember& member) {
  codeName(member.file.name, std::min(kZipShort, tarLeft_ / 2));
  tarLeft_ -= 2 * member.file.name.size();
  const auto size = codeFileSize(member.file, kZipLong);
  codeTime(member.modified, memberModified_, 10);
  codeTime(member.accessed, memberAccessed_, 11);
  member.hoursBehind = static_cast<std::uint32_t>(codeNumber(member.hoursBehind, 12, 24));
  const std::uint32_t type = coder_.code(flags_, member.markedAsText * 2u + member.deflated,
                                         {1, 2 + static_cast<std::uint64_t>(member.file.kind)});
  if (type > 3) throw std::runtime_error("invalid Mozilla ZIP flags");
  member.markedAsText = type / 2 == 1;
  member.deflated = type % 2 == 1;
  if (member.deflated) {
    hasDeflate_ = true;
    // A match needs at least two bits for at most 258 bytes. Every
    // compressed block uses at least ten more bits for header and end.
    // The final block has no length field in the manifest.
    const auto bits = std::uint64_t{std::min(tarLeft_, kZipLong)} * 8;
    const auto dataBits = (std::uint64_t{size} + 128) / 129;
    if (bits < dataBits + 10) throw std::runtime_error("oversized Mozilla DEFLATE stream");
    const auto limit = static_cast<std::size_t>((bits - dataBits) / 10 - 1);
    const auto count = codeNumber(member.blockLengths.size(), 13, limit);
    const auto minBits = dataBits + (std::uint64_t{count} + 1) * 10;
    tarLeft_ -= static_cast<std::size_t>((minBits + 7) / 8);
    resizeRecords(member.blockLengths, count, metadataLeft_);
    // Each literal or match accounts for at least one byte of output.
    auto left = size;
    for (auto& length : member.blockLengths) {
      length = codeNumber(length, 14, left);
      left -= length;
    }
  } else {
    consume(tarLeft_, size);
  }
  member.file.contents.resize(size);
}

std::size_t ManifestCoder::codeFileSize(File& file, std::size_t limit) {
  const auto kind =
      coder_.code(flags_, static_cast<std::uint32_t>(file.kind), {2, hashText(file.extension())});
  if (kind >= kKinds) throw std::runtime_error("unknown Mozilla file kind");
  file.kind = static_cast<Kind>(kind);
  const auto size = codeNumber(file.contents.size(), 16 + kind, std::min(limit, expandedLeft_));
  if (file.kind == Kind::kObject && size < EcoffLayout::kFixedHeaderSize)
    throw std::runtime_error("short Mozilla object header");
  if (file.kind == Kind::kPicture && size < 13 + 1)  // GIF header and trailer
    throw std::runtime_error("short Mozilla GIF");
  if (file.kind == Kind::kInterfaces && size < 32 + 1)  // XPT header and annotation
    throw std::runtime_error("short Mozilla type library");
  expandedLeft_ -= size;
  return size;
}

// A name is likely to start like the one before it, so a letter is predicted from the one at
// the same place there, for as long as the names agree.
void ManifestCoder::codeName(std::string& name, std::size_t limit) {
  constexpr char kEnd = 0;
  std::string result;
  std::uint64_t component = 0;  // hash of what comes after the last slash
  std::size_t place = 0;        // where we are in the previous name
  while (true) {
    const auto byteAgo = [&](std::size_t age) -> std::uint64_t {
      return result.size() < age ? 0 : static_cast<std::uint8_t>(result[result.size() - age]);
    };
    const std::uint64_t lastTwo = byteAgo(1) | byteAgo(2) << 8;
    const std::uint64_t expected =
        place < previousName_.size() ? static_cast<std::uint8_t>(previousName_[place]) : 0;
    const std::uint64_t agreement = place == result.size() ? 1 : 0;
    const char next = result.size() < name.size() ? name[result.size()] : kEnd;
    const char letter = static_cast<char>(
        coder_.code(letters_, static_cast<std::uint8_t>(next),
                    {hashOf({expected, agreement, byteAgo(1)}), lastTwo, lastTwo | byteAgo(3) << 16,
                     lastTwo | byteAgo(3) << 16 | byteAgo(4) << 24 | byteAgo(5) << 32, component,
                     hashOf({component, expected})}));
    if (letter == kEnd) break;
    if (result.size() == limit) throw std::runtime_error("Mozilla file name too long");
    result.push_back(letter);
    component = letter == '/' ? 0 : hashOf({component, static_cast<std::uint8_t>(letter)});
    // After a difference, go on behind the next dot or slash that both have.
    if (place < previousName_.size() && previousName_[place] == letter) {
      ++place;
    } else if (letter == '.' || letter == '/') {
      const std::size_t found = previousName_.find(letter, place);
      place = found == std::string::npos ? previousName_.size() : found + 1;
    }
  }
  previousName_ = name = result;
}

std::size_t ManifestCoder::codeNumber(std::size_t value, std::uint64_t about, std::size_t limit) {
  return numbers_.codeBounded(coder_, value, limit, about);
}

void ManifestCoder::codeTime(std::uint32_t& time, std::uint32_t& previous, std::uint64_t about) {
  const std::int64_t difference = std::int64_t{time} - previous;
  const auto delta = numbers_.code(coder_, difference, about);
  if (delta < -std::int64_t{previous} || delta > std::numeric_limits<std::uint32_t>::max() - previous)
    throw std::runtime_error("invalid Mozilla timestamp");
  time = previous = static_cast<std::uint32_t>(previous + delta);
}

}  // namespace silpack::mozilla
