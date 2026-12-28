#include "files/mozilla/identifier_forecast.h"

#include <algorithm>
#include <bit>

#include "core/hash.h"

namespace silpack::mozilla {
namespace {

using std::uint32_t;
using std::uint64_t;
using std::uint8_t;

enum : uint32_t { kOutside, kLower, kUpper, kDigit, kSeparator };

uint32_t kind(uint8_t c) {
  if (c >= 'a' && c <= 'z') return kLower;
  if (c >= 'A' && c <= 'Z') return kUpper;
  if (c >= '0' && c <= '9') return kDigit;
  return c == '_' || c == '$' ? kSeparator : kOutside;
}

}  // namespace

void IdentifierForecast::choose(const text::TextState& state, std::size_t setting) {
  const auto& code = state.code();
  const auto& data = state.history().bytes();
  current_ = {.previous = words_[0].name,
              .earlier = words_[1].name,
              .bracket = code.nameOfBracket(),
              .shape = code.shape() & 0xFFFFFF,
              .first = code.firstToken(),
              .start = data.size(),
              .section = state.section(),
              .clock = clock_,
              .setting = static_cast<uint32_t>(setting),
              .before = data.back()};
  if (!count_) return;
  const Word& c = current_;
  const uint64_t place = hashOf({setting, c.before});
  const uint64_t two = state.history().lastBytes() & 65535;
  match_.ask({setting, c.previous, c.earlier, c.before, place, two, c.shape, c.first, c.bracket,
              code.previous(1), code.previous(2), code.argument(), code.depth(), code.previousFirstToken(),
              hashOf({c.previous, c.before}), code.previousIndent()});
  const auto score = [&](std::size_t i) {
    const Word& w = words_[i];
    const auto rank = std::min(i, std::size_t{20});
    const auto age = static_cast<uint64_t>(std::bit_width(c.clock - w.clock));
    const auto width = std::min(w.length, std::size_t{15});
    const auto frequency = static_cast<uint64_t>(std::bit_width(w.frequency));
    const uint64_t same = (w.previous == c.previous) | (uint64_t{w.earlier == c.earlier} << 1) |
                          (uint64_t{w.before == c.before} << 2) | (uint64_t{w.shape == c.shape} << 3);
    const bool local = c.section == w.section;
    const float extra = match_.offer(
        i, {rank, age, width, frequency, w.name, w.previous, w.kind, w.setting, w.before, w.after, local,
            same, w.first == c.first, w.bracket == c.bracket, w.shape, w.name == c.first});
    scores_.score(static_cast<uint32_t>(i),
                  {rank,
                   hashOf({place, rank}),
                   hashOf({place, w.before}),
                   hashOf({place, w.after}),
                   hashOf({c.shape, rank}),
                   hashOf({c.shape, w.kind}),
                   hashOf({age, w.before, c.before}),
                   hashOf({age, same, local}),
                   hashOf({age, w.kind, width}),
                   hashOf({place, w.kind, width}),
                   hashOf({place, frequency}),
                   hashOf({age, w.name}),
                   hashOf({place, w.name}),
                   hashOf({c.previous, w.name}),
                   hashOf({c.first, w.name}),
                   hashOf({c.bracket, w.name}),
                   hashOf({c.before, w.before, w.after}),
                   hashOf({same, place}),
                   hashOf({same, rank}),
                   hashOf({frequency, age, local, setting}),
                   hashOf({width, age, local, frequency}),
                   hashOf({place, c.first == w.first, c.bracket == w.bracket}),
                   hashOf({w.kind, setting, local, w.setting}),
                   hashOf({w.kind, c.shape, w.before}),
                   hashOf({c.previous, w.previous}),
                   hashOf({w.name, c.before, local}),
                   hashOf({same, c.first == w.first, c.bracket == w.bracket, local})},
                  extra);
  };
  myTeam().run(count_ * (scores_.kTime + match_.kTime), [&](std::size_t share, std::size_t shares) {
    const Range some = shareOf(count_, share, shares, 4);
    for (std::size_t i = some.begin; i < some.end; ++i) score(i);
    scores_.addWeights(some);
  });
  weights_ = scores_.probabilities(1, count_);
}

void IdentifierForecast::remember(std::size_t end, uint8_t delimiter) {
  current_.after = delimiter;
  current_.length = end - current_.start;
  current_.frequency = 1;
  ++clock_;
  std::size_t i = 0;
  while (i < count_ && words_[i].name != current_.name) ++i;
  if (i < count_) {
    scores_.learn(static_cast<uint32_t>(i));
    match_.learn(weights_, static_cast<uint32_t>(i));
    current_.frequency += words_[i].frequency;
  } else if (count_ < kCandidates) {
    ++count_;
  } else {
    --i;
  }
  while (i > 0) {
    words_[i] = words_[i - 1];
    --i;
  }
  words_[0] = current_;
}

void IdentifierForecast::next(const text::TextState& state, std::size_t setting) {
  const auto& bytes = state.history().bytes();
  const uint8_t c = bytes.back();
  const auto k = kind(c);
  // Split names at separators and at capitals following lowercase letters.
  // The component contexts ignore case even though the forecast keeps it.
  if (!k || (k == kUpper && lower_) || k == kSeparator) {
    if (parts_[0]) {
      parts_[2] = parts_[1];
      parts_[1] = parts_[0];
      parts_[0] = 0;
    }
  }
  if (k) parts_[0] = hashOf({parts_[0], k == kUpper ? c + 32u : c});
  lower_ = k == kLower;
  if (!k) {
    if (current_.name) remember(bytes.size() - 1, c);
    choose(state, setting);
  } else {
    if (!current_.name) current_.kind = k;
    current_.name = hashOf({current_.name, c});
  }
  // Restrict the forecast to words that match so far. A complete match
  // contributes the delimiter that followed its previous occurrence.
  const std::size_t used = bytes.size() - current_.start;
  chances_.fill(0);
  float sum = 0;
  for (std::size_t i = 0; i < count_; ++i) {
    const Word& w = words_[i];
    if (used > w.length) continue;
    if (used &&
        !std::equal(bytes.data() + current_.start, bytes.data() + bytes.size(), bytes.data() + w.start))
      continue;
    chances_[bytes[w.start + used]] += weights_[i];
    sum += weights_[i];
  }
  const float scale = 1.0f / (sum + 0.00001f);
  for (float& p : chances_) p = p * scale + 0.00001f;
}

}  // namespace silpack::mozilla
