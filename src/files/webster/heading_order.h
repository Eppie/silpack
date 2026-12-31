#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <vector>

#include "core/coding/bit_predictor.h"
#include "core/model/stretch_squash.h"
#include "files/webster/markup_codes.h"

namespace silpack::webster {

// Predict a headword one letter at a time. Learn letter counts by suffix
// from preceding headwords. While the previous spelling is still a possible
// prefix, also try truncating the distribution at the previous letter.
// Ordering is soft evidence. Markup, punctuation and exceptions are legal.
class HeadingOrder {
  struct Counts {
    unsigned id = 0, total = 0, unique = 0;
    std::array<std::uint16_t, 27> freq{};
  };
  std::vector<Counts> counts_{1u << 18};
  std::array<Counts*, 7> recent_{};
  struct Dist {
    float all = 0, sorted = 0, move = 0, hazard = 0, copy = 0, permitted = 0;
  };
  std::array<Dist, 512> tree_{};
  struct Weight {
    float value = 0, squares = 9;
  };
  std::array<Weight, 6 * 512> weights_{};
  struct Feature {
    unsigned key;
    float value;
  };
  std::array<Feature, 6 * 5> active_{};
  unsigned used_ = 0, suffix_ = 0, len_ = 0, role_ = 0, start_ = 0, bound_ = 0;
  float prediction_ = 0;
  static unsigned index(unsigned c) {
    c |= 32;
    return c >= 'a' && c <= 'z' ? c - 'a' + 1 : 0;
  }

 public:
  void begin(unsigned before, bool equal, bool start, unsigned role) {
    role_ = role;
    start_ = start;
    bound_ = equal ? index(before) : 0;
    std::array<float, 27> p;
    p.fill(1.f / 27);
    recent_.fill(nullptr);
    // Back off from suffixes up to length six. A zero before the word
    // distinguishes its beginning from the same letters inside a word.
    for (unsigned k = 0; k <= std::min<unsigned>(len_ + 1, 6); k++) {
      unsigned id = (suffix_ & ((1u << (5 * k)) - 1)) | (1u << (5 * k));
      auto& row = counts_[id * 2654435769u >> 14];
      recent_[k] = &row;
      if (row.id != id) {
        row = {};
        row.id = id;
        continue;
      }
      const float smooth = 2 + row.unique * 1.5f;
      for (unsigned i = 0; i < 27; i++) p[i] = (row.freq[i] + smooth * p[i]) / (row.total + smooth);
    }
    tree_.fill({});
    float tail = 0;
    for (unsigned i = 0; i < 27; ++i) {
      unsigned c = i ? (start_ ? 'A' : 'a') + i - 1 : closingTag(Element::kHeadword);
      bool copy = equal && c == before;
      bool permitted = !bound_ || i >= bound_;
      float eligible = permitted ? p[i] : 0;
      float higher = permitted && !copy ? p[i] : 0;
      // A large intervening mass makes a jump less plausible.
      float hazard = higher / (.05f + tail);
      tail += higher;
      for (unsigned node = (c + 256) / 2; node; node /= 2) {
        Dist& d = tree_[node];
        d.all += p[i];
        d.sorted += eligible;
        d.move += higher;
        d.hazard += hazard;
        d.copy += copy ? 1 : 0;
        d.permitted += permitted ? 1 : 0;
      }
      tree_[256 + c] = {p[i], eligible, higher, hazard, copy ? 1.f : 0.f, permitted ? 1.f : 0.f};
    }
  }
  BitProbability32 predict(BitProbability32 base, unsigned prefix, unsigned bit) {
    used_ = 0;
    if (base < 429497u || base > 4294537799u) return base;
    const float x = float(double(base) / 4294967296.);
    auto odds = stretch(x);
    unsigned strength = std::min(7u, unsigned(std::abs(odds)));
    float correction = 0;
    auto add = [&](unsigned v, float f) {
      if (f == 0) return;
      active_[used_++] = {v, f};
      correction += weights_[v].value * f;
    };
    // Learn separately how much to trust each comparison, conditioned
    // on spelling phase, confidence, bit position and bit prefix.
    auto signal = [&](unsigned j, float f) {
      unsigned id = j * 512;
      add(id, f);
      add(id + 1 + role_, f);
      add(id + 16 + role_ * 8 + strength, f);
      add(id + 96 + role_ * 8 + bit, f);
      add(id + 176 + prefix, f);
    };
    auto vote = [](float l, float r) { return (r - l) / (r + l + 1.e-7f); };
    const Dist& l = tree_[2 * prefix];
    const Dist& r = tree_[2 * prefix + 1];
    signal(0, vote(l.all, r.all));
    if (bound_) {
      signal(1, vote(l.sorted, r.sorted) - vote(l.all, r.all));
      signal(2, r.copy - l.copy);
      signal(3, float(l.permitted == 0) - float(r.permitted == 0));
      signal(4, vote(l.move, r.move));
      signal(5, vote(l.hazard, r.hazard) - vote(l.move, r.move));
    }
    prediction_ = squash(std::clamp(odds + correction, -15.f, 15.f));
    return BitProbability32(prediction_ * 4294967296.);
  }
  void learn(int bit) {
    for (unsigned j = 0; j < used_; ++j) {
      const auto& f = active_[j];
      auto& w = weights_[f.key];
      const float d = f.value * (bit - prediction_);
      w.squares += d * d;
      w.value += .03f * d / std::sqrt(w.squares);
    }
  }
  void end(unsigned x) {
    unsigned c = index(x);
    if (c || x == closingTag(Element::kHeadword)) {
      for (auto row : recent_)
        if (row) {
          if (row->freq[c]++ == 0) row->unique++;
          if (++row->total >= 60000) {
            row->total = 0;
            for (auto& v : row->freq) {
              v = (v + 1) / 2;
              row->total += v;
            }
          }
        }
    }
    if (c) {
      suffix_ = (suffix_ << 5) + c;
      len_++;
    } else
      suffix_ = len_ = 0;
  }
};
}  // namespace silpack::webster
