#include "files/ooffice/code_history.h"

#include <algorithm>

#include "core/hash.h"

namespace silpack::ooffice {
namespace {

constexpr std::array<std::size_t, CodeHistory::kMatches> kMinLengths = {4, 8, 20, 6, 12, 24};
constexpr int kTableBits = 20;
constexpr std::size_t kLongestCompared = 64;
constexpr int kMaxMisses = 8;
constexpr int kLongEnoughToForgive = 16;
constexpr int kLengths = 32;

}  // namespace

CodeHistory::CodeHistory() : instructions_(kBlanks) {
  for (std::size_t i = 0; i < kMatches; ++i) {
    matches_[i].minLength = kMinLengths[i];
    matches_[i].key = i < kExactMatches ? &CodeInstruction::full : &CodeInstruction::canonical;
    matches_[i].lastSeen.resize(std::size_t{1} << kTableBits);
  }
}

void CodeHistory::add(const CodeInstruction& x) {
  instructions_.push_back(x);
  for (Match& match : matches_) update(match);
}

void CodeHistory::update(Match& match) {
  const std::size_t size = instructions_.size();
  if (match.position > 0) {
    if (instructions_[match.position].*match.key == instructions_.back().*match.key) {
      ++match.length;
    } else {
      match.length = 0;
      ++match.misses;
    }
    ++match.position;
    if (match.misses > kMaxMisses) match.position = 0;
  }
  if (size >= kBlanks + match.minLength) {
    std::uint64_t hash = 0;
    for (std::size_t age = 1; age <= match.minLength; ++age) hash = hashOf({hash, last(age).*match.key});
    std::uint32_t& lastSeen = match.lastSeen[hash >> (64 - kTableBits)];
    if (lastSeen > 0 && (match.position == 0 || match.length < static_cast<int>(match.minLength))) {
      std::size_t length = 0;
      while (length < kLongestCompared && length + 1 < lastSeen &&
             instructions_[lastSeen - 1 - length].*match.key == instructions_[size - 1 - length].*match.key) {
        ++length;
      }
      if (length >= match.minLength && static_cast<int>(length) > match.length) {
        match.position = lastSeen;
        match.length = static_cast<int>(length);
        match.misses = 0;
      }
    }
    lastSeen = static_cast<std::uint32_t>(size);
  }
  if (match.length > kLongEnoughToForgive) match.misses = 0;
  if (match.position >= size) match.position = 0;
}

std::uint32_t CodeHistory::situation(std::size_t match) const {
  const Match& m = matches_[match];
  return static_cast<std::uint32_t>(std::min(m.length, kLengths - 1) * (kMaxMisses + 1) +
                                    std::min(m.misses, kMaxMisses));
}

std::size_t CodeHistory::lengthLevel(std::size_t firstMatch) const {
  for (std::size_t i = kExactMatches; i-- > 0;) {
    const Match& match = matches_[firstMatch + i];
    if (match.position > 0) {
      return 1 + i * kLengths + static_cast<std::size_t>(std::min(match.length, kLengths - 1));
    }
  }
  return 0;
}

}  // namespace silpack::ooffice
