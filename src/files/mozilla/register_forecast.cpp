#include "files/mozilla/register_forecast.h"

#include <algorithm>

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

uint32_t age(uint32_t clock, uint32_t stamp) {
  if (stamp == 0) return 18;
  const auto delta = clock - stamp;
  return delta > 31 ? 17 : std::min(16u, delta);
}

}  // namespace

void RegisterForecast::reset() {
  registers_ = {};
  lastRead_ = lastTemp_ = lastSaved_ = saved_ = arguments_ = 0;
  nextArgument_ = kFirstArgument;
  clock_ = lastCall_ = lastOperation_ = previousWrite_ = 0;
}

void RegisterForecast::observe(uint32_t word) {
  ++clock_;
  const uint32_t op = word >> 26, a = field(word, 21, 5), b = field(word, 16, 5);
  lastOperation_ = op;
  const auto read = [&](uint32_t r) {
    Register& reg = registers_[r];
    reg.read = clock_;
    reg.reader = op;
    ++reg.uses;
    lastRead_ = r;
  };
  const auto write = [&](uint32_t r) {
    if (r != kZero) {
      registers_[r] = {.written = clock_, .writer = op};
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
    if (!field(word, 12, 1)) read(b);
    write(field(word, 0, 5));
  } else if (op == kJump || op == kBranchToProcedure) {
    if (op == kJump) read(b);
    if (op == kBranchToProcedure || field(word, 14, 2) == kCall) {
      lastCall_ = clock_;
      write(0);
      arguments_ = 0;
      nextArgument_ = kFirstArgument;
    }
  } else if (op >= kFirstBranch) {
    read(a);
  } else if (!isFloat(op)) {
    read(b);
    if (op == kStoreQuad && b == kStack) saved_ |= 1u << a;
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
  match_.ask({op, f.position, f.operation, f.function, f.first, f.second, dest, lastOperation_,
              previousWrite_, argument, call, start, lastRead_, arguments_, hashOf({op, f.first}),
              hashOf({op, lastOperation_})});
  uint32_t unused = 0;
  for (uint32_t r = 0; r < kCount; ++r) {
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
    const float interaction =
        match_.offer(r, {r, g, w, a, uses, tied, fresh, reg.writer, reg.reader, live, saved, unused, next,
                         r == argument, hashOf({reg.writer, w}), hashOf({g, free, uses})});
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
                   hashOf({dest, r, a, fresh})},
                  interaction);
    if (g == 1 && free) ++unused;
  }
  chances_ = scores_.probabilities(f.isOperand ? 8 : 1);
  return chances_;
}

void RegisterForecast::learn(uint32_t actual) {
  scores_.learn(actual);
  match_.learn(chances_, actual);
}

}  // namespace silpack::mozilla
