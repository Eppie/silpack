#include "files/ooffice/jump_coder.h"

#include <algorithm>

#include "core/hash.h"

namespace silpack::ooffice {
namespace {

using namespace x86;
using std::uint64_t;

constexpr std::uint32_t kLongestShortJump = 127;

/// A number on a scale that gets coarser for large ones.
uint64_t coarse(std::uint32_t number) {
  uint64_t level = 0;
  for (; number > 3; number >>= 1) ++level;
  return level * 4 + number;
}

std::uint32_t above(std::uint32_t number, int byte) { return byte == 3 ? 0 : number >> (8 * byte + 8); }
std::uint32_t byteOf(std::uint32_t number, int byte) { return number >> (8 * byte) & 0xFF; }

}  // namespace

JumpCoder::JumpCoder(FieldCoder& coder, const CodeState& state)
    : coder_(coder),
      state_(state),
      targets_({.features = kFeatures, .situations = 256}),
      short_({.name = "short jump",
              .sets = {32, 64},
              .scorer = &targets_,
              .usesForecast = true,
              .correctForecast = true}),
      long_({.name = "long jump", .sets = {128, 16}, .scorer = &targets_}) {}

void JumpCoder::findNearest(std::uint32_t next) {
  nearest_.fill(kNowhere);
  auto label = state_.labels.from(next);
  for (std::size_t i = 0; i + 1 < kNearest && label != state_.labels.end(); ++i, ++label) {
    nearest_[i] = label->first - next;
  }
  if (state_.lastJump != 0) nearest_[kNearest - 1] = state_.lastJump - next;
}

uint64_t JumpCoder::whatWasTested() const {
  const CodeInstruction& a = state_.last(1);
  if (a.modRm < 0) return 0;
  if (!isInMemory(a.modRm)) return state_.machine.identity(a.rm());
  return hashOf({static_cast<uint64_t>(a.displacement), static_cast<uint64_t>(a.rm())});
}

void JumpCoder::describeTargets(int size, std::uint32_t next) {
  if (coder_.isDryRun()) return;
  constexpr std::uint32_t kMostLabels = 24;
  constexpr std::size_t kMostInstructions = 200;
  constexpr std::size_t kMostUnlikely = 80;
  constexpr std::uint32_t kFarthestBack = 100000;

  candidates_.clear();
  features_.clear();
  const Machine& m = state_.machine;
  const CodeInstruction &x = state_.current, &a = state_.last(1);
  const uint64_t s = hashOf({isJump(x.opcode), size == 1}),
                 t = hashOf({x.opcode, static_cast<uint64_t>(size)});
  const uint64_t labels = atMost(state_.labels.size(), 6);

  // Ahead: where other jumps go.
  std::uint32_t rank = 0;
  const auto base = size == 1 ? state_.labels.nextInstruction() : next;
  for (auto i = state_.labels.from(base); i != state_.labels.end() && rank <= kMostLabels; ++i, ++rank) {
    const auto& [position, label] = *i;
    if (size == 4 && position >= JumpLabels::kForward) break;
    if (size == 1 && position - base > kLongestShortJump) break;
    const uint64_t isLast = position == state_.lastJump, r = atMost(rank, 6),
                   distance = coarse(position - base);
    const uint64_t references = atMost(label.references, 4),
                   age = atMost(state_.history.size() - label.jumpedAt, 20);
    const uint64_t isSameTest = label.machine.flags == m.flags(), isSameLive = label.machine.live == m.live();
    const uint64_t depth = static_cast<uint64_t>(label.machine.depth) - static_cast<uint64_t>(m.depth());
    candidates_.push_back(position - base);
    features_.insert(features_.end(), {
                                          hashOf({s, r, isLast}),
                                          hashOf({s, isLast, label.source, x.opcode}),
                                          hashOf({s, distance, r}),
                                          hashOf({s, references, r, isLast, labels}),
                                          hashOf({s, isLast, age, a.opcode}),
                                          hashOf({s, isSameTest, isLast, r, a.form}),
                                          hashOf({t, depth, isLast, r}),
                                          hashOf({s, label.source, a.form, isLast}),
                                          hashOf({t, distance, isLast, references}),
                                          hashOf({s, isSameLive, isLast, r, a.opcode}),
                                      });
  }

  // Back: any instruction of this function, most of all those after a jump.
  const std::uint32_t farthest = size == 1 ? kLongestShortJump + 1 : kFarthestBack;
  for (std::size_t age = 1; age <= kMostInstructions; ++age) {
    const CodeInstruction &to = state_.last(age), &before = state_.last(age + 1);
    if (to.length() == 0 || to.position < state_.functionStart || next - to.position > farthest) break;
    if (size == 4 && next - to.position <= kLongestShortJump) continue;
    const uint64_t isLabel = to.isLabel, isAfterJump = isJump(before.opcode),
                   distance = coarse(next - to.position);
    if (size == 4 && !isLabel && !isAfterJump && age > kMostUnlikely) continue;
    enum Feature : uint64_t { kFirst = 1000 };
    candidates_.push_back(to.position - next);
    features_.insert(features_.end(),
                     {
                         hashOf({s, kFirst, isLabel, isAfterJump}),
                         hashOf({s, kFirst + 1, to.form, isLabel}),
                         hashOf({s, kFirst + 2, distance, isLabel, isAfterJump}),
                         hashOf({s, kFirst + 3, to.opcode, before.opcode}),
                         hashOf({t, kFirst + 4, isLabel, distance}),
                         hashOf({s, kFirst + 5, to.form, before.form}),
                         hashOf({s, kFirst + 6, isAfterJump, before.form == a.form, to.opcode, a.opcode}),
                         hashOf({s, kFirst + 7, to.form, a.form}),
                         hashOf({s, kFirst + 8, isAfterJump, to.opcode}),
                         hashOf({s, kFirst + 9, isLabel, to.opcode, distance}),
                     });
  }
  if (size == 1) {
    for (std::uint32_t& candidate : candidates_) candidate &= 0xFF;
  }
  targets_.describe(candidates_, features_, 8 * size,
                    (x.opcode & 15u) * 8 + (isJump(x.opcode) ? 128 : 0) + atMost(rank, 7));
  targets_.begin();
}

std::int32_t JumpCoder::codeDistance(std::int32_t distance, int size, std::uint32_t next) {
  describeTargets(size, next);
  findNearest(size == 1 ? state_.labels.nextInstruction() : next);
  return size == 1 ? codeShort(distance) : codeLong(distance);
}

std::int32_t JumpCoder::codeShort(std::int32_t distance) {
  const Machine& m = state_.machine;
  const CodeInstruction &x = state_.current, &a = state_.last(1), &b = state_.last(2), &c = state_.last(3),
                        &d = state_.last(4);
  const uint64_t o = x.opcode, call = state_.lastCalls[0], tested = whatWasTested();
  const uint64_t instructions = static_cast<uint64_t>(m.instructions());
  const std::size_t kind = (x.opcode & 15u) + (isJump(x.opcode) ? 16 : 0);
  const uint64_t forms = hashOf({a.form, b.form});
  const auto last = [&](uint64_t key) { return lastDistances_[key]; };
  const auto expected = [&](std::size_t match) -> Guess {
    const CodeInstruction* const i = state_.history.expected(match);
    if (!i || i->opcode != x.opcode) return {};
    return {i->immediate & 0xFF, state_.history.situation(match)};
  };
  const auto near = [&](std::size_t i) -> Guess {
    const auto to = static_cast<std::int32_t>(nearest_[i]);
    if (to != static_cast<std::int8_t>(to)) return {};
    return {to & 0xFF, static_cast<std::uint32_t>(kind)};
  };
  const std::uint32_t byte = coder_.code(
      short_, static_cast<std::uint32_t>(distance) & 0xFF,
      {.contexts = {o,
                    hashOf({o, a.form}),
                    hashOf({o, a.form, b.form}),
                    hashOf({o, a.full, b.full}),
                    hashOf({o, a.full, b.full, c.full}),
                    hashOf({o, nearest_[0]}),
                    hashOf({o, nearest_[0], nearest_[1]}),
                    hashOf({o, nearest_[4]}),
                    hashOf({o, a.opcode, b.opcode, c.opcode}),
                    hashOf({o, m.flags()}),
                    hashOf({m.live(), o}),
                    hashOf({o, nearest_[1]}),
                    hashOf({o, nearest_[2]}),
                    hashOf({o, instructions / 4}),
                    hashOf({o, a.opcode, nearest_[0]}),
                    hashOf({o, a.form, b.form, c.form, d.form}),
                    hashOf({o, a.canonical, b.canonical}),
                    hashOf({o, call, atMost(state_.sinceCall, 6)}),
                    hashOf({o, state_.functionStart, a.opcode}),
                    hashOf({o, last(a.form)}),
                    hashOf({o, last(o), a.opcode}),
                    hashOf({o, last(forms)}),
                    hashOf({o, state_.formsSinceBreak}),
                    hashOf({o, a.full, call}),
                    hashOf({o, instructions, 7}),
                    hashOf({o, m.live(), a.form, nearest_[0]}),
                    hashOf({o, a.full, b.form, c.form}),
                    hashOf({o, tested}),
                    hashOf({o, tested, a.opcode, call})},
       .guesses = {expected(0), expected(1), expected(2), near(0), near(1), near(2), near(3), near(4)},
       .sets = {kind, atMost(nearest_[0], 63)}});
  const auto result = static_cast<std::int8_t>(byte);
  if (result > 0) {
    for (const uint64_t key : {a.form, o, forms}) lastDistances_[key] = byte;
  }
  return result;
}

std::int32_t JumpCoder::codeLong(std::int32_t distance) {
  const Machine& m = state_.machine;
  const CodeInstruction &x = state_.current, &a = state_.last(1), &b = state_.last(2), &c = state_.last(3);
  const auto number = static_cast<std::uint32_t>(distance);
  std::uint32_t result = 0;
  for (int i = 3; i >= 0; --i) {
    const uint64_t p = hashOf({result, static_cast<uint64_t>(i)});
    const uint64_t s = hashOf({p, x.opcode});
    const auto guess = [&](std::uint32_t value, std::uint32_t situation) -> Guess {
      if (above(value, i) != result) return {};
      return {static_cast<int>(byteOf(value, i)), situation};
    };
    const auto expected = [&](std::size_t match) -> Guess {
      const CodeInstruction* const e = state_.history.expected(match);
      if (!e || e->opcode != x.opcode) return {};
      return guess(static_cast<std::uint32_t>(e->immediate), state_.history.situation(match));
    };
    const auto near = [&](std::size_t j) -> Guess {
      return nearest_[j] == kNowhere ? Guess{} : guess(nearest_[j], static_cast<std::uint32_t>(i));
    };
    const std::uint32_t byte = coder_.code(
        long_, byteOf(number, i),
        {.contexts = {s, hashOf({s, a.form}), hashOf({s, a.form, b.form}), hashOf({s, a.full, b.full}),
                      hashOf({s, nearest_[0]}), hashOf({s, nearest_[4]}),
                      hashOf({s, a.opcode, b.opcode, c.opcode}), hashOf({s, m.flags()}),
                      hashOf({s, nearest_[1]}), hashOf({s, static_cast<uint64_t>(m.instructions()) / 4}), p,
                      hashOf({s, nearest_[3]})},
         .guesses = {expected(0), expected(1), expected(2), near(0), near(1), near(2), near(3), near(4)},
         .sets = {static_cast<std::size_t>(i) * 32 + (x.opcode & 31u), static_cast<std::size_t>(i)}});
    result = result << 8 | byte;
  }
  return static_cast<std::int32_t>(result);
}

}  // namespace silpack::ooffice
