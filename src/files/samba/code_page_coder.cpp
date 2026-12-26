#include "files/samba/code_page_coder.h"

#include <algorithm>
#include <bit>
#include <cmath>

#include "core/hash.h"
#include "core/model/logistic.h"

namespace silpack::samba {
namespace {

constexpr std::size_t kBigPage = 1000;
constexpr float kLearningRate = 1.2f;
constexpr int kNear = 4;  // characters

/// A number on a coarse scale from 0 to 39, with the sign.
int levelOf(std::int64_t number) {
  const int length = std::bit_width(static_cast<std::uint64_t>(std::abs(number)));
  return number < 0 ? 20 + length : length;
}

/// The same in seven steps.
std::size_t jumpKind(int level) {
  constexpr std::array kLimits = {0, 3, 6, 8, 19, 26};
  return static_cast<std::size_t>(std::ranges::lower_bound(kLimits, level) - kLimits.begin());
}

}  // namespace

CodePageCoder::Block CodePageCoder::blockOf(std::size_t character) {
  if (character >= kFirstCompatible) return kCompatible;
  if (character >= kFirstPrivate) return kPrivate;
  if (character >= kFirstSyllable) return kSyllables;
  return character >= kFirstIdeograph ? kIdeographs : kOther;
}

CodePageCoder::CodePageCoder(SymbolCoder& coder, const CharacterNames& names)
    : coder_(coder),
      allCharacters_(kBlocks),
      pagesWith_(kCharacters),
      parts_(kCharacters),
      worth_(kQuestions * kAnswers),
      experience_(worth_.size()),
      change_(worth_.size()) {
  for (std::size_t i = 0; i < kCharacters - 1; ++i) {
    if (!names.nameOf(static_cast<std::uint16_t>(i)).empty()) {
      allCharacters_[blockOf(i)].push_back(static_cast<std::uint16_t>(i));
    }
  }
}

void CodePageCoder::code(CodePage& page) {
  if (page.runs.empty()) return;
  startPage();
  for (CodePage::Run& run : page.runs) {
    run.entries.resize(static_cast<std::size_t>(numbers_.code(coder_, static_cast<std::int64_t>(run.entries.size()), 1)));
    add(run.before);
    for (Entry& entry : run.entries) codeEntry(entry);
  }
  finishPage();
}

void CodePageCoder::startPage() {
  entries_.clear();
  unused_ = allCharacters_;
  placeOf_.assign(kCharacters + kNear, -1);
  lastJump_ = 0;
  std::ranges::fill(worth_, 0.0f);
  std::ranges::fill(experience_, 0.0f);
}

void CodePageCoder::finishPage() {
  const bool isBig = entries_.size() >= kBigPage;
  std::vector<std::uint16_t> page(256);
  for (std::size_t i = 0; i < entries_.size(); ++i) {
    const auto [code, character] = entries_[i];
    if (pagesWith_[character] < 15) ++pagesWith_[character];
    if (code < page.size()) page[code] = character;
    if (isBig) parts_[character] = static_cast<std::uint8_t>(parts_[character] * 4 + 1 + i * 3 / entries_.size());
  }
  if (isBig) placesInBigPages_.push_back(placeOf_);
  if (!isBig) smallPages_.push_back(std::move(page));
}

void CodePageCoder::add(Entry entry) {
  std::vector<std::uint16_t>& unused = unused_[blockOf(entry.character)];
  const auto found = std::ranges::lower_bound(unused, entry.character);
  if (found != unused.end() && *found == entry.character) unused.erase(found);
  if (placeOf_[entry.character] < 0) placeOf_[entry.character] = static_cast<int>(entries_.size());
  entries_.push_back(entry);
}

void CodePageCoder::codeEntry(Entry& entry) {
  const Entry last = entries_.back();
  const std::int64_t lastStep = entries_.size() < 2 ? 1 : last.code - entries_[entries_.size() - 2].code;
  const std::int64_t step = numbers_.code(coder_, std::int64_t{entry.code} - last.code, hashOf({last.code & 0xFFu, 2}),
                                          hashOf({static_cast<std::uint64_t>(lastStep), last.code & 0xFFu, last.code > 0xFFu}));
  entry.code = static_cast<std::uint16_t>(last.code + step);

  // What followed the last character when it was there before, if it was.
  const auto place = static_cast<std::size_t>(placeOf_[last.character]) + 1;
  const std::uint16_t sameFollower = place < entries_.size() ? entries_[place].character : std::uint16_t{0};
  std::uint32_t kind = entry.character == entry.code          ? kSameAsCode
                       : placeOf_[entry.character] < 0        ? static_cast<std::uint32_t>(blockOf(entry.character))
                       : entry.character == sameFollower      ? kSameFollower
                                                              : kUsed;
  kind = coder_.code(kind_, kind, {lastKinds_[0], hashOf({lastKinds_[0], lastKinds_[1]}), hashOf({lastKinds_[0], entry.code / 256u})});
  lastKinds_ = {kind, lastKinds_[0]};
  switch (kind) {
    case kSameAsCode: entry.character = entry.code; break;
    case kSameFollower: entry.character = sameFollower; break;
    case kUsed: entry.character = static_cast<std::uint16_t>(coder_.codeEvenly(entry.character, 16)); break;
    default: entry.character = codeUnused(entry.code, entry.character, static_cast<Block>(kind)); break;
  }
  add(entry);
}

std::uint16_t CodePageCoder::codeUnused(std::uint16_t code, std::uint16_t character, Block block) {
  const std::vector<std::uint16_t>& unused = unused_[block];
  nextRank_ = static_cast<std::size_t>(std::ranges::upper_bound(unused, entries_.back().character) - unused.begin());
  answers_.resize(unused.size());
  sums_.resize(unused.size() + 1);
  for (std::size_t i = 0; i < unused.size(); ++i) {
    answers_[i] = answersFor(unused[i], i, code);
    float score = 0.0f;
    for (const std::uint16_t answer : answers_[i]) score += worth_[answer];
    sums_[i + 1] = sums_[i] + static_cast<double>(exponential(std::clamp(score, -20.0f, 20.0f)));
  }
  const std::size_t chosen =
      coder_.codeWeighted(sums_, static_cast<std::size_t>(std::ranges::lower_bound(unused, character) - unused.begin()));
  learn(chosen);
  lastJump_ = levelOf(static_cast<std::int64_t>(chosen) - static_cast<std::int64_t>(nextRank_));
  return unused[chosen];
}

CodePageCoder::Answers CodePageCoder::answersFor(std::size_t character, std::size_t rank, std::size_t code) const {
  const auto isUsed = [&](std::size_t other) { return placeOf_[other] >= 0; };
  std::size_t below = 1;  // how far it is to the next used character
  while (below < 32 && below < character && !isUsed(character - below)) ++below;
  std::size_t above = 1;
  while (above < kNear && !isUsed(character + above)) ++above;
  const std::size_t part = code >> 12;
  const std::size_t jump = jumpKind(lastJump_);
  const int neighbor = below < character ? placeOf_[character - below] : -1;
  const auto age = neighbor < 0 ? std::size_t{15}
                                : static_cast<std::size_t>(levelOf(static_cast<std::int64_t>(entries_.size()) - neighbor));

  // How far it is from an earlier character in this page to the new one in another page.
  const auto distance = [&](std::size_t pagesAgo, std::size_t charactersAgo) -> std::size_t {
    if (placesInBigPages_.size() < pagesAgo || entries_.size() < charactersAgo) return 0;
    const std::vector<int>& places = placesInBigPages_[placesInBigPages_.size() - pagesAgo];
    const int from = places[entries_[entries_.size() - charactersAgo].character];
    const int to = places[character];
    return to < 0 ? 1 : from < 0 ? 2 : 3 + static_cast<std::size_t>(levelOf(to - from));
  };
  // How many of the small pages have it at the same place.
  std::size_t votes = 0;
  if (code < 256) {
    for (const auto& page : smallPages_) votes += page[code] == character;
  }

  const std::size_t farBelow = std::min<std::size_t>(below, kNear) - 1;
  Answers answers = {
      static_cast<std::uint16_t>(static_cast<std::size_t>(levelOf(static_cast<std::int64_t>(rank) - static_cast<std::int64_t>(nextRank_))) * 8 + jump),
      static_cast<std::uint16_t>((farBelow * 4 + above - 1) * 16 + part),
      static_cast<std::uint16_t>((below - 1) * 4 + jump / 2),
      static_cast<std::uint16_t>(parts_[character]),
      static_cast<std::uint16_t>(age * 4 + farBelow),
      static_cast<std::uint16_t>(distance(1, 1)),
      static_cast<std::uint16_t>(distance(2, 1)),
      static_cast<std::uint16_t>(distance(1, 2)),
      static_cast<std::uint16_t>(distance(2, 2)),
      static_cast<std::uint16_t>(std::min<std::size_t>(votes, 15) * 16 + pagesWith_[character]),
      static_cast<std::uint16_t>(character >> 8),
  };
  for (std::size_t i = 0; i < kQuestions; ++i) answers[i] = static_cast<std::uint16_t>(answers[i] + i * kAnswers);
  return answers;
}

void CodePageCoder::learn(std::size_t chosen) {
  const double all = sums_.back();
  for (std::size_t i = 0; i < answers_.size(); ++i) {
    const auto p = static_cast<float>((sums_[i + 1] - sums_[i]) / all);
    for (const std::uint16_t answer : answers_[i]) change_[answer] -= p;
  }
  for (const std::uint16_t answer : answers_[chosen]) change_[answer] += 1.0f;
  for (const Answers& answers : answers_) {
    for (const std::uint16_t answer : answers) {
      const float change = change_[answer];
      if (change == 0.0f) continue;
      experience_[answer] += std::abs(change);
      worth_[answer] += kLearningRate * change / std::sqrt(experience_[answer] + 0.3f);
      change_[answer] = 0.0f;
    }
  }
}

}  // namespace silpack::samba
