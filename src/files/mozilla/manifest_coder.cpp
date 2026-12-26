#include "files/mozilla/manifest_coder.h"

#include <algorithm>

#include "core/hash.h"

namespace silpack::mozilla {

void ManifestCoder::code(Package& package) {
  package.zerosAtEnd = codeNumber(package.zerosAtEnd, 1);
  package.entries.resize(codeNumber(package.entries.size(), 1));
  for (TarEntry& entry : package.entries) codeEntry(entry);
}

void ManifestCoder::codeEntry(TarEntry& entry) {
  codeName(entry.file.name);
  const std::uint32_t type =
      coder_.code(flags_, entry.isFolder * 2u + entry.isZip, {0, hashText(entry.file.extension())});
  entry.isFolder = type / 2 == 1;
  entry.isZip = type % 2 == 1;
  entry.mode = static_cast<std::uint32_t>(codeNumber(entry.mode, 2 + type));
  codeTime(entry.modified, entryModified_, 8);
  if (entry.isZip) {
    entry.members.resize(codeNumber(entry.members.size(), 9));
    for (ZipMember& member : entry.members) codeMember(member);
  } else if (!entry.isFolder) {
    codeFile(entry.file);
  }
}

void ManifestCoder::codeMember(ZipMember& member) {
  codeName(member.file.name);
  codeFile(member.file);
  codeTime(member.modified, memberModified_, 10);
  codeTime(member.accessed, memberAccessed_, 11);
  member.hoursBehind = static_cast<std::uint32_t>(codeNumber(member.hoursBehind, 12));
  const std::uint32_t type = coder_.code(flags_, member.markedAsText * 2u + member.deflated,
                                         {1, 2 + static_cast<std::uint64_t>(member.file.kind)});
  member.markedAsText = type / 2 == 1;
  member.deflated = type % 2 == 1;
  if (!member.deflated) return;
  member.blockLengths.resize(codeNumber(member.blockLengths.size(), 13));
  for (std::size_t& length : member.blockLengths) length = codeNumber(length, 14);
}

void ManifestCoder::codeFile(File& file) {
  const auto kind =
      coder_.code(flags_, static_cast<std::uint32_t>(file.kind), {2, hashText(file.extension())});
  file.kind = static_cast<Kind>(kind % kKinds);
  file.contents.resize(codeNumber(file.contents.size(), 16 + kind));
}

// A name is likely to start like the one before it, so a letter is predicted from the one at
// the same place there, for as long as the names agree.
void ManifestCoder::codeName(std::string& name) {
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

std::size_t ManifestCoder::codeNumber(std::size_t value, std::uint64_t about) {
  return static_cast<std::size_t>(numbers_.code(coder_, static_cast<std::int64_t>(value), about));
}

void ManifestCoder::codeTime(std::uint32_t& time, std::uint32_t& previous, std::uint64_t about) {
  const std::int64_t difference = std::int64_t{time} - previous;
  time = previous = static_cast<std::uint32_t>(previous + numbers_.code(coder_, difference, about));
}

}  // namespace silpack::mozilla
