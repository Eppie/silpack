#include "files/mozilla/register_forecast.h"

#include <algorithm>
#include <bit>

#include "core/hash.h"
#include "files/mozilla/alpha.h"

namespace silpack::mozilla {
namespace {

using std::uint32_t;
using std::uint64_t;

uint32_t group(uint32_t r) {
  if (r == 0 || r >= 26) return r;
  if (r < 9 || r >= 22) return 1;  // temporary
  return r < 16 ? 2 : 3;           // preserved or argument
}

enum Role : uint32_t {
  kPadding = 1,
  kMove,
  kLiteral,
  kArithmetic,
  kLogical,
  kShift,
  kMultiply,
  kSpill,
  kStore,
  kSave,
  kSetGlobal,
  kSetStack,
  kSetConstant,
  kAddress,
  kReload,
  kGlobalLoad,
  kCalleeLoad,
  kQuad,
  kOtherLoad,
  kInvoke,
  kGoTo,
  kIndirect,
  kConditional,
  kFloating,
  kRestore
};

Role classify(uint32_t word, uint32_t saved) {
  const uint32_t op = word >> 26, a = field(word, 21, 5), b = field(word, 16, 5);
  if (word == kNoOperation1 || word == kNoOperation2) return kPadding;
  if (op == kBranchToSubroutine || (op == kJump && field(word, 14, 2) == kCall)) return kInvoke;
  if (op == kJump) return kIndirect;
  if (op >= kFirstBranch) return op == kBranch ? kGoTo : kConditional;
  if (isInteger(op)) {
    // A logical OR with the zero register often implements moves
    // and loads of small literals.
    if (op == 0x11 && field(word, 5, 7) == 0x20) {
      if (field(word, 0, 5) == kZero) return kPadding;
      return field(word, 12, 1) ? kLiteral : kMove;
    }
    return static_cast<Role>(kArithmetic + (op - kFirstInteger));
  }
  if (isFloat(op)) return kFloating;
  if (op == kStoreQuad && b == kStackPointer && (a == kReturnAddress || group(a) == 2)) return kSave;
  if ((op >= 0x0D && op <= 0x0F) || (op >= 0x24 && op < 0x28) || op >= kStoreLong)
    return b == kStackPointer ? kSpill : kStore;
  if (op == kLoadAddress || op == kLoadAddressHigh) {
    if (a == kGlobalPointer) return kSetGlobal;
    if (a == kStackPointer) return kSetStack;
    return b == kZero ? kSetConstant : kAddress;
  }
  if (b == kStackPointer) return op == kLoadQuad && ((saved >> a) & 1u) ? kRestore : kReload;
  if (b == kGlobalPointer) return kGlobalLoad;
  if (a == kProcedureValue) return kCalleeLoad;
  return op == kLoadQuad ? kQuad : kOtherLoad;
}

uint32_t age(uint32_t clock, uint32_t stamp) {
  if (stamp == 0) return 18;
  const auto delta = clock - stamp;
  return delta > 31 ? 17 : std::min(16u, delta);
}

}  // namespace

void RegisterForecast::reset() {
  registers_ = {};
  currentWriters_ = writers_ = 0;
  roles_ = {};
  events_ = {};
  lastBranch_ = lastPair_ = priorOperation_ = blocks_ = 0;
  lastRead_ = lastTemp_ = lastSaved_ = saved_ = arguments_ = 0;
  nextArgument_ = kFirstArgument;
  clock_ = lastCall_ = lastOperation_ = previousWrite_ = 0;
}

void RegisterForecast::observe(uint32_t word) {
  ++clock_;
  const uint32_t op = word >> 26, a = field(word, 21, 5), b = field(word, 16, 5);
  const auto role = classify(word, roles_.saved);
  roles_.pipeline = (roles_.pipeline << 5) | role;
  roles_.operand = 0;
  if (role == kSave) roles_.saved |= 1u << a;
  if (role == kRestore) roles_.restored |= 1u << a;
  priorOperation_ = lastOperation_;
  lastOperation_ = op;
  uint32_t inputs = 0, readPosition = 0;
  if (op >= kFirstBranch || op == kJump) {
    lastBranch_ = clock_;
    ++blocks_;
  }
  roles_.branchAge = std::min(clock_ - lastBranch_, 16u);
  lastPair_ = (a << 5) | b;
  for (auto& v : events_) v <<= 2;
  const auto read = [&](uint32_t r) {
    Register& reg = registers_[r];
    if (r != kZero && word != kNoOperation1) {
      if (r >= kFirstArgument && r <= kLastArgument && !reg.written && !lastCall_)
        roles_.inputs |= 1u << (r - kFirstArgument);
      roles_.operand = roles_.operand * 32 + group(r);
      roles_.pending &= ~(1u << r);
      roles_.lastRead = r;
    }
    if (!reg.firstUse) reg.firstUse = clock_;
    if (role == kConditional) reg.tested = clock_;
    if (baseFirst(op) && !readPosition && op != kLoadAddressHigh) reg.pointer = clock_;
    ++readPosition;
    inputs |= 1u << r;
    events_[r] |= readPosition;
    reg.previousReader = reg.reader;
    reg.readerPosition = readPosition;
    reg.read = clock_;
    reg.reader = op;
    ++reg.uses;
    lastRead_ = r;
  };
  const auto write = [&](uint32_t r) {
    if (r != kZero) {
      roles_.operand = roles_.operand * 32 + group(r);
      roles_.bank = group(r);
      roles_.origins[r] = role;
      // A temporary or the result register is pending until read or clobbered.
      if (r == 0 || group(r) == 1) roles_.pending |= 1u << r;
      events_[r] |= 3;
      Register& reg = registers_[r];
      const bool move = role == kMove && a == kZero && b != kZero;
      if (move && group(r) == 3) {
        registers_[b].passed |= 1u << (r - kFirstArgument);
        registers_[b].lastPass = clock_;
      }
      const bool incoming = move && group(b) == 3 && !registers_[b].written && !lastCall_;
      currentWriters_ |= 1u << r;
      writers_ |= 1u << r;
      reg = {.written = clock_,
             .writer = op,
             .writes = reg.writes + 1,
             .previousWrite = reg.written,
             .previousReader = reg.reader,
             .inputs = inputs,
             .function = isInteger(op) ? field(word, 5, 7) : 0,
             .base = b,
             .block = blocks_,
             .argument = incoming ? b
                         : move   ? registers_[b].argument
                                  : 0u};
      previousWrite_ = r;
      if (group(r) == 1) lastTemp_ = r;
      if (group(r) == 2) lastSaved_ = r;
      if (group(r) == 3) {
        arguments_ |= 1u << r;
        while ((arguments_ >> nextArgument_) & 1) ++nextArgument_;
      }
    }
  };
  if (isInteger(op)) {
    read(a);
    if (!field(word, 12, 1))
      read(b);
    else
      roles_.operand += 1u << 10;  // literal instead of a second source
    write(field(word, 0, 5));
  } else if (op == kJump || op == kBranchToSubroutine) {
    if (op == kJump)
      read(b);
    else if (a != kZero)
      roles_.operand = group(a);  // link register of a direct call
    if (op == kBranchToSubroutine || field(word, 14, 2) == kCall) {
      roles_.pending = 0;
      roles_.called = true;
      lastCall_ = clock_;
      write(0);
      arguments_ = 0;
      currentWriters_ = 0;
      nextArgument_ = kFirstArgument;
    }
  } else if (op >= kFirstBranch) {
    read(a);
  } else if (!isFloat(op)) {
    read(b);
    if (op == kStoreQuad && b == kStackPointer) saved_ |= 1u << a;
    if ((op >= 0x0D && op <= 0x0F) || (op >= 0x24 && op < 0x28) || op >= 0x2C)
      read(a);
    else
      write(a);
  }
}

std::span<const float> RegisterForecast::forecast(const Field& f) {
  const uint64_t op = hashOf({f.operation, f.function, f.position});
  const uint64_t dest = f.isDestination;
  const auto call = age(clock_, lastCall_);
  const auto start = std::min(clock_, 16u);
  const uint32_t argument = std::min(nextArgument_, 22u);
  match_.ask({op,
              f.position,
              f.operation,
              f.function,
              f.first,
              f.second,
              dest,
              lastOperation_,
              previousWrite_,
              argument,
              call,
              start,
              lastRead_,
              arguments_,
              hashOf({op, f.first}),
              hashOf({op, lastOperation_}),
              roles_.recent(1),
              roles_.recent(2),
              roles_.branchAge,
              roles_.operand,
              roles_.bank,
              roles_.lastRead,
              roles_.inputs,
              roles_.unrestored(),
              roles_.pending,
              lastPair_,
              priorOperation_,
              lastTemp_,
              lastSaved_,
              saved_,
              roles_.origins[previousWrite_],
              f.first < kCount ? roles_.origins[f.first] : 0u});
  // The allocator tends to reuse a temporary once its value has been
  // consumed. Estimate pressure from values with no use since the call.
  uint32_t pressure = 0, pending = 0;
  const auto branch = age(clock_, lastBranch_);
  for (uint32_t r = 0; r < kCount; ++r) {
    const auto& reg = registers_[r];
    if (reg.written && !reg.uses && reg.written >= lastCall_) {
      ++pressure;
      if (group(r) == 1) pending |= 1u << r;
    }
  }
  // How many registers before each one are like this.
  struct Earlier {
    uint32_t unused = 0, unseen = 0, recent = 0, savedRank = 0;
  };
  std::array<Earlier, kCount + 1> earlier;
  for (uint32_t r = 0; r < kCount; ++r) {
    const Register& reg = registers_[r];
    const uint32_t g = group(r);
    Earlier& next = earlier[r + 1] = earlier[r];
    if (g == 1) {
      next.unseen += !reg.written;
      next.recent += age(clock_, std::max(reg.written, reg.read)) <= 4;
      next.unused += !reg.written || reg.uses || reg.written < lastCall_;  // it is free
    }
    if (g == 2) next.savedRank += ((saved_ >> r) & 1) && !reg.uses;
  }
  const auto temporaries = currentWriters_ & 0x03ff01feu;
  const auto savedMask = writers_ & 0xfe00u;
  const auto frontier = static_cast<uint32_t>(std::bit_width(temporaries));
  const auto saveFrontier = static_cast<uint32_t>(std::bit_width(savedMask));
  const auto score = [&](uint32_t r) {
    const auto [unused, unseen, recent, savedRank] = earlier[r];
    const Register& reg = registers_[r];
    const uint32_t g = group(r);
    const uint32_t w = age(clock_, reg.written);
    const uint32_t a = age(clock_, reg.read);
    const uint32_t uses = std::min(reg.uses, 4u);
    const bool live = reg.written > 0 && !uses;
    const bool fresh = reg.written >= lastCall_;
    const uint32_t tied = (r == f.first) + 2u * (r == f.second);
    const uint32_t next = (r - previousWrite_) & 31;
    const auto saved = (saved_ >> r) & 1;
    const auto free = !live || (!fresh && g == 1);
    const auto past = age(clock_, reg.previousWrite);
    const auto access = age(clock_, std::max(reg.written, reg.read));
    const auto writeCount = std::min(reg.writes, 3u);
    const auto firstUse = age(clock_, reg.firstUse);
    const auto block = std::min(3u, blocks_ - reg.block);
    // Test for a dependency in either direction between the first
    // operand and this candidate, independent of their physical numbers.
    uint32_t pair = 0;
    if (f.first < kCount)
      pair = ((reg.inputs >> f.first) & 1u) | (((registers_[f.first].inputs >> r) & 1u) << 1);
    const auto event = events_[r] & 255;
    const auto neighbor = ((pending << 1) >> r) & 7;
    const auto history = (currentWriters_ >> r) & 1;
    const auto origin = reg.argument;
    const auto offset = (r - frontier) & 31;
    const auto fromSaved = (r - saveFrontier) & 31;
    const auto surroundings = ((currentWriters_ << 2) >> r) & 31;
    const auto pass = age(clock_, reg.lastPass);
    const auto pointer = age(clock_, reg.pointer);
    const auto tested = age(clock_, reg.tested);
    const auto use = hashOf({origin, reg.passed, reg.pointer > 0, reg.tested > 0});

    const float interaction = match_.offer(r, {r,
                                               g,
                                               w,
                                               a,
                                               uses,
                                               tied,
                                               fresh,
                                               reg.writer,
                                               reg.reader,
                                               live,
                                               saved,
                                               unused,
                                               next,
                                               r == argument,
                                               hashOf({reg.writer, w}),
                                               hashOf({g, free, uses}),
                                               event,
                                               firstUse,
                                               reg.function,
                                               reg.readerPosition,
                                               block,
                                               writeCount,
                                               access,
                                               use,
                                               reg.base,
                                               pair,
                                               surroundings,
                                               offset,
                                               reg.passed,
                                               savedRank,
                                               roles_.origins[r],
                                               (r - lastTemp_) & 31});
    scores_.score(r,
                  {hashOf({dest, r}),
                   hashOf({op, r}),
                   hashOf({op, g}),
                   hashOf({op, tied}),
                   hashOf({dest, g, w, uses}),
                   hashOf({dest, g, a}),
                   hashOf({op, w}),
                   hashOf({op, a}),
                   hashOf({dest, g, live, fresh}),
                   hashOf({dest, r, next}),
                   hashOf({dest, next, g}),
                   hashOf({dest, reg.writer, w}),
                   hashOf({dest, reg.reader, a}),
                   hashOf({op, reg.writer, uses}),
                   hashOf({op, reg.reader}),
                   hashOf({dest, g, unused, w < 18}),
                   hashOf({op, uses, fresh}),
                   hashOf({op, f.first, r}),
                   hashOf({dest, tied, live}),
                   hashOf({dest, start, r}),
                   hashOf({dest, call, r}),
                   hashOf({dest, r, lastOperation_}),
                   hashOf({op, g, w, uses}),
                   hashOf({dest, r, w, uses}),
                   hashOf({dest, r, saved}),
                   hashOf({op, g, fresh, saved}),
                   hashOf({dest, g, r == lastRead_, w}),
                   hashOf({op, next}),
                   hashOf({op, r, w, fresh}),
                   hashOf({op, r, call}),
                   hashOf({dest, r, free, unused}),
                   hashOf({op, g, free, (r - lastTemp_) & 31}),
                   hashOf({dest, g, r == argument}),
                   hashOf({dest, g, (r - lastSaved_) & 31}),
                   hashOf({op, reg.writer, w}),
                   hashOf({dest, r, a, fresh}),
                   hashOf({dest, g, w, block}),
                   hashOf({dest, g, a, block}),
                   hashOf({dest, g, w, past}),
                   hashOf({dest, g, writeCount}),
                   hashOf({op, g, reg.writer, reg.function}),
                   hashOf({op, g, reg.base}),
                   hashOf({op, g, reg.readerPosition}),
                   hashOf({op, g, firstUse}),
                   hashOf({op, access}),
                   hashOf({op, pair}),
                   hashOf({dest, g, pair, tied}),
                   hashOf({dest, g, event}),
                   hashOf({op, event}),
                   hashOf({dest, g, unseen}),
                   hashOf({dest, g, recent}),
                   hashOf({dest, g, savedRank, saved}),
                   hashOf({op, r, pressure}),
                   hashOf({op, access, g}),
                   hashOf({op, g, w, priorOperation_}),
                   hashOf({op, r, branch}),
                   hashOf({op, g, w, branch}),
                   hashOf({op, g, block, uses}),
                   hashOf({dest, g, neighbor}),
                   hashOf({dest, g, access, free}),
                   hashOf({dest, g, live, reg.previousReader}),
                   hashOf({dest, g, writeCount, free, unused}),
                   hashOf({op, g, w, lastOperation_}),
                   hashOf({op, g, a, lastOperation_}),
                   hashOf({dest, g, pair, w}),
                   hashOf({op, r, lastPair_}),
                   hashOf({dest, r, w, block}),
                   hashOf({dest, g, reg.base, uses}),
                   hashOf({op, origin, argument}),
                   hashOf({op, origin, reg.passed}),
                   hashOf({op, g, pointer, uses}),
                   hashOf({op, g, tested}),
                   hashOf({op, pass, reg.passed}),
                   hashOf({dest, g, use}),
                   hashOf({dest, g, surroundings}),
                   hashOf({dest, g, offset, history, uses}),
                   hashOf({dest, g, fromSaved, saved}),
                   hashOf({op, g, offset, event}),
                   hashOf({op, g, offset}),
                   hashOf({op, g, surroundings}),
                   hashOf({dest, g, history, free}),
                   hashOf({dest, g, origin, f.first}),
                   hashOf({dest, g, history, savedRank}),
                   hashOf({op, g, offset, tied})},
                  interaction);
  };
  scores_.scoreAll(kCount, match_.kTime, score);
  return scores_.probabilities(f.isOperand ? 8 : 1);
}

void RegisterForecast::learn(uint32_t actual) { match_.learnWith(scores_, actual, 0.15f); }

}  // namespace silpack::mozilla
