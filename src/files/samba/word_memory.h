#pragma once

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>

#include "core/array.h"
#include "core/bytes.h"
#include "core/hash.h"
#include "core/model/stretch_squash.h"
#include "core/text/text_state.h"
#include "files/samba/forecast_correction.h"
#include "files/samba/scope_forecast.h"

namespace silpack::samba {

// Remember words across source files and manuals. A word here is a run of letters,
// so that common parts of identifiers can be found in comments, and vice versa.
//
// Look up recent words in several contexts. These might be the preceding pair of
// words, the type of the last expression or the argument of a call. Learn how much
// weight to give each list by how well its words agree with what comes next.
class WordMemory {
  using Key = std::uint64_t;
  using Index = std::uint32_t;
  using Byte = std::uint8_t;
  using Probabilities = std::span<const float>;
  static constexpr std::size_t kContexts = 18;
  static constexpr std::size_t kDepth = 16;
  static constexpr std::size_t kBits = 21;
  static constexpr std::size_t kRecords = 1 << 17;
  static constexpr std::size_t kFeatures = 14;
  // Word positions refer to the shared text history.
  struct Name {
    Key id = 0;
    Key lower = 0;
    std::size_t start = 0;
    std::size_t length = 0;
  };
  // A circular buffer holds one record for each occurrence of a word. Each
  // previous link follows one context back to the last time we saw it.
  struct Record {
    Name name;
    std::array<Index, kContexts> previous;
  };
  struct Slot {
    Index id = 0;
    Index recent = 0;
  };
  struct Offer {
    std::size_t start, length;
    float mass;
    std::size_t source;
  };
  struct Group {
    std::array<std::uint16_t, kFeatures> keys;
    float mass = 0;
    float posterior = 0;
  };
  struct Weight {
    float value = 0;
    float sum = 2.0f;
  };
  Array<Slot> slots_{1 << kBits};
  Array<Record> records_{kRecords};
  Array<Weight> weights_{1 << 16};
  std::array<Key, kContexts> contexts_{};
  std::array<Group, kContexts> groups_{};
  std::array<Offer, kContexts * kDepth> offers_{};
  std::array<float, 256> outside_{}, probabilities_{};
  bool ready_ = false;
  std::size_t num_ = 0;
  std::size_t section_ = 0;
  Index counter_ = 1;
  Name word_, last_, before_;
  Key first_ = 0, role_ = 0, type_ = 0, suffix_ = 0;
  Byte lastSep_ = 0;
  float escape_ = 0, stop_ = 1;
  bool enabled_ = false;
  static bool letter(Byte b) { return (b | 32) >= 'a' && (b | 32) <= 'z'; }
  static Index slot(Key k) { return static_cast<Index>(k >> (64 - kBits)); }

  void reset() {
    num_ = 0;
    word_ = last_ = before_ = {};
    first_ = role_ = type_ = suffix_ = 0;
    stop_ = 1;
    lastSep_ = 0;
    enabled_ = false;
  }

  void prepare(const text::TextState& state, const ScopeForecast& scope) {
    const auto& code = state.code();
    const auto& bytes = state.history().bytes();
    const auto shape = code.shape() & 0xffff;
    const auto coarse = static_cast<Key>(state.kind());
    const auto part = coarse * 4 + static_cast<Key>(code.part());
    const auto call = code.nameOfBracket();
    auto& q = contexts_;
    std::size_t n = 0;
    q[n++] = last_.lower;
    q[n++] = hashOf({last_.lower, before_.lower});
    q[n++] = before_.lower;
    q[n++] = hashOf({last_.lower, lastSep_});
    q[n++] = hashOf({code.previous(1), code.previous(2)});
    q[n++] = hashOf({part, lastSep_});
    q[n++] = hashOf({part, shape});
    q[n++] = first_ ? hashOf({first_, lastSep_}) : 0;
    q[n++] = hashOf({section_, part});
    q[n++] = hashOf({coarse, scope.functionName(), scope.blockDepth(), lastSep_});
    q[n++] = call ? hashOf({call, code.argument()}) : 0;
    q[n++] = type_ ? hashOf({type_, lastSep_}) : 0;
    q[n++] = role_ ? hashOf({role_, shape}) : 0;
    q[n++] = suffix_ ? hashOf({suffix_, lastSep_}) : 0;
    q[n++] = scope.fieldOwner();
    q[n++] = hashOf({code.previous(1), part, section_});
    q[n++] = hashOf({scope.functionName(), part, scope.blockDepth(), section_});
    q[n++] = hashOf({code.firstToken(), part, code.indent()});
    num_ = 0;
    enabled_ = true;
    // Leave a choice with fixed score zero for the spelling network.
    float total = 1.0f;
    for (std::size_t g = 0; g < kContexts; ++g) {
      auto& group = groups_[g];
      group.mass = group.posterior = 0;
      if (!q[g]) continue;
      q[g] = hashOf({q[g], g});
      const auto key = q[g];
      const auto& old = slots_[slot(key)];
      if (old.id != static_cast<Index>(key)) continue;
      auto index = old.recent;
      const auto start = num_;
      float sum = 0;
      Key recent = 0;
      std::size_t equal = 0;
      Key distance = 0;
      for (std::size_t t = 0; t < kDepth && index && counter_ - index < kRecords; ++t) {
        const auto& rec = records_[index % kRecords];
        const auto& name = rec.name;
        const auto weight = 1.0f / (1.0f + 0.16f * static_cast<float>(t));
        sum += weight;
        if (t == 0) {
          recent = name.id;
          distance = static_cast<Key>(std::bit_width(bytes.size() - name.start));
        }
        equal += recent == name.id;
        offers_[num_++] = {name.start, name.length, weight, g};
        index = rec.previous[g];
      }
      if (num_ == start) continue;
      // A list that almost always suggests the same word is different from
      // one with many alternatives. Also consider its age and which context
      // produced it.
      const auto len = num_ - start;
      const auto ratio = equal * 4 / len;
      const auto bucket = static_cast<Key>(std::bit_width(len));
      const std::array<Key, kFeatures> factors = {g,
                                                  bucket,
                                                  distance,
                                                  part,
                                                  ratio,
                                                  lastSep_,
                                                  hashOf({g, distance}),
                                                  hashOf({g, bucket}),
                                                  hashOf({g, ratio, bucket}),
                                                  hashOf({g, part}),
                                                  hashOf({g, lastSep_}),
                                                  hashOf({g, distance, ratio}),
                                                  hashOf({part, bucket, distance}),
                                                  hashOf({g, last_.lower})};
      float score = -2.9f;
#ifdef __clang__
#pragma clang loop unroll(disable)
#endif
      for (std::size_t i = 0; i < factors.size(); ++i) {
        auto k = static_cast<std::uint16_t>(hashOf({i, factors[i]}));
        group.keys[i] = k;
        score += weights_[k].value;
      }
      group.mass = exponential(std::clamp(score, -14.f, 14.f));
      total += group.mass;
      for (std::size_t i = start; i < num_; ++i) offers_[i].mass *= group.mass / sum;
    }
    for (std::size_t i = 0; i < num_; ++i) offers_[i].mass /= total;
#ifdef __clang__
#pragma clang loop unroll(disable)
#endif
    for (auto& group : groups_) group.mass /= total;
    escape_ = 1.0f / total;
  }
  void finish(const text::TextState& state, const ScopeForecast& scope) {
    // Each surviving occurrence supplies its share of the probability of
    // the word. The network can also spell the word directly. The gradient
    // for a list score is its posterior share minus its prior share.
    if (enabled_) {
      float sum = std::max(escape_ * stop_, 1.0e-13f);
      for (std::size_t i = 0; i < num_; ++i) {
        const auto& o = offers_[i];
        if (o.length == word_.length) {
          groups_[o.source].posterior += o.mass;
          sum += o.mass;
        }
      }
      auto& record = records_[counter_ % kRecords];
      record.name = word_;
      for (std::size_t g = 0; g < kContexts; ++g) {
        auto& group = groups_[g];
        if (group.mass > 0) {
          const float error = group.posterior / sum - group.mass;
#ifdef __clang__
#pragma clang loop unroll(disable)
#endif
          for (auto key : group.keys) {
            auto& w = weights_[key];
            w.sum += error * error;
            w.value += 0.13f * error / std::sqrt(w.sum);
          }
        }
        const auto key = contexts_[g];
        if (!key) continue;
        auto& entry = slots_[slot(key)];
        record.previous[g] = entry.id == static_cast<Index>(key) ? entry.recent : 0;
        entry = {static_cast<Index>(key), counter_};
      }
      ++counter_;
    }
    before_ = last_;
    last_ = word_;
    word_ = {};
    if (!first_) first_ = last_.lower;
    role_ = scope.semanticRole();
    type_ = scope.semanticType();
    suffix_ = 0;
    const auto& bytes = state.history().bytes();
    for (std::size_t i = last_.length; i > 0 && last_.length - i < 18; --i) {
      const auto c = bytes[last_.start + i - 1];
      suffix_ = hashOf({suffix_, c | 32u});
    }
  }
  void predict(const Bytes& bytes, Probabilities base) {
    if (num_ == 0) return;
    // The network serves as a fallback for the part not predicted by the
    // lists. Leave its estimate of whether a word starts here unchanged.
    float mass = 0;
    for (std::size_t j = 0; j < num_; ++j) mass += offers_[j].mass;
    if (mass <= 0) return;
    const bool start = word_.length == 0;
    const float factor = (start ? 0.76f : 0.90f) / (escape_ + mass);
    float available = 0;
    stop_ = 0;
    for (std::size_t i = 0; i < 256; ++i) {
      if (letter(static_cast<Byte>(i)))
        available += base[i];
      else
        stop_ += base[i];
      outside_[i] = base[i];
    }
    if (start) {
      for (auto& x : outside_) x /= std::max(available, 0.001f);
    } else
      available = 1.f;
    probabilities_.fill(0);
    float finish = 0;
    for (std::size_t j = 0; j < num_; ++j) {
      const auto& o = offers_[j];
      const auto c = bytes[o.start + word_.length];
      const auto amount = o.mass * available * factor;
      if (word_.length == o.length) {
        // Some separators repeat with the word, especially in source code.
        finish += amount * 0.65f;
        probabilities_[c] += amount * 0.35f;
      } else
        probabilities_[c] += amount;
    }
    const float keep = 1.0f - mass * factor;
    finish /= std::max(stop_, 0.000001f);
    for (std::size_t i = 0; i < 256; ++i) {
      probabilities_[i] += base[i] * (letter(static_cast<Byte>(i)) ? keep : start ? 1.0f : keep + finish);
    }
    correctOdds(base, probabilities_);
    ready_ = true;
  }

 public:
  Probabilities probabilities() const {
    return ready_ ? Probabilities(probabilities_) : Probabilities(kNeutralOdds);
  }
  void next(const text::TextState& state, Probabilities base, const ScopeForecast& scope) {
    ready_ = false;
    if (section_ != state.section()) {
      section_ = state.section();
      reset();
      return;
    }
    if (state.kind() == text::TextKind::kPdfFrame || state.kind() == text::TextKind::kPdfPage) return;
    const auto& bytes = state.history().bytes();
    const auto c = bytes.back();
    if (letter(c)) {
      if (!word_.length) word_.start = bytes.size() - 1;
      word_.id = hashOf({word_.id, c});
      word_.lower = hashOf({word_.lower, c | 32u});
      if (num_) {
        escape_ *= std::clamp(outside_[c], 0.00025f, 1.0f);
        // Discard words with a different prefix. Preserve chronological
        // order within each list so the sums have a fixed rounding order.
        std::size_t kept = 0;
        for (std::size_t i = 0; i < num_; ++i) {
          auto& o = offers_[i];
          if (o.length <= word_.length || bytes[o.start + word_.length] != c) continue;
          offers_[kept++] = o;
        }
        num_ = kept;
      }
      ++word_.length;
    } else {
      const bool same = c <= ' ' && word_.length == 0 && enabled_;
      if (word_.length) finish(state, scope);
      if (c == '\n') first_ = 0;
      if (c > ' ') lastSep_ = c;
      if (!same) prepare(state, scope);
    }
    predict(bytes, base);
  }
};
}  // namespace silpack::samba
