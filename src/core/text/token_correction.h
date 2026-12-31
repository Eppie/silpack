#pragma once

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>

#include "core/array.h"
#include "core/bytes.h"
#include "core/coding/bit_predictor.h"
#include "core/model/stretch_squash.h"

namespace silpack::text {

// Adjust the final bit odds using the different ways earlier words might
// continue. A familiar fragment can complete a new compound name. A repeated
// expression can use a different name for a variable it mentions twice.
class TokenCorrection {
  using Byte = std::uint8_t;
  using Key = std::uint32_t;
  static constexpr std::size_t kLists = 6;
  static constexpr std::size_t kDepth = 16;
  static constexpr std::size_t kSlots = 1 << 16;
  static constexpr std::size_t kTokens = 1 << 18;
  static constexpr std::size_t kWindow = 12;
  static constexpr std::size_t kOffers = kDepth * 3;

  static bool lower(Byte c) { return c >= 'a' && c <= 'z'; }
  static bool upper(Byte c) { return c >= 'A' && c <= 'Z'; }
  static bool digit(Byte c) { return c >= '0' && c <= '9'; }
  static bool name(Byte c) { return lower(c) || upper(c) || digit(c) || c == '_'; }

  static Key append(Key a, Key b) { return a * 16777619u ^ b; }
  static Key key(Key a, Key b, Key c) {
    Key x = append(append(a, b), c);
    x ^= x >> 16;
    x *= 0x7feb352du;
    x ^= x >> 15;
    x *= 0x846ca68bu;
    return (x ^ (x >> 16)) | 1u;
  }

  struct State {
    Key word = 0, part = 0;
    Key separators = 0, style = 0, runs = 0;
    Key file = 0, shape = 0;
    std::size_t length = 0, characters = 0;
    bool compound = false;
    Byte last = 0;

    Key role() const {
      if (!length) return last == ' ' ? 7u : last == '\n' || last == '\t' ? 8u : 9u;
      if (!characters) return 6;
      if (digit(last)) return 5;
      if (upper(last)) return 4;
      return compound ? 3u : length < 3 ? 1u : 2u;
    }

    void take(Byte c) {
      if (name(c)) {
        if (!length) shape = upper(c) ? 2u : lower(c) ? 1u : digit(c) ? 3u : 4u;
        if (length && (c == '_' || digit(c) != digit(last) || (upper(c) && lower(last)))) {
          if (characters) compound = true;
          part = 0;
          characters = 0;
        }
        if (c != '_') {
          part = append(part, c | 32u);
          ++characters;
        }
        word = append(word, c);
        ++length;
      } else {
        separators = (separators << 8) | c;
        word = part = 0;
        length = characters = 0;
        compound = false;
      }
      const Key kind = lower(c)    ? 1u
                       : upper(c)  ? 2u
                       : digit(c)  ? 3u
                       : c == '_'  ? 4u
                       : c == ' '  ? 5u
                       : c == '\t' ? 6u
                       : c == '\n' ? 7u
                                   : 8u + c % 8u;
      if (kind != (runs & 15u)) runs = (runs << 4) | kind;
      style = (style << 4) | kind;
      last = c;
    }
  };

  template <typename T>
  struct List {
    Key id = 0;
    std::uint32_t count = 0;
    std::array<T, kDepth> values{};
    void push(T value) {
      values[count % kDepth] = value;
      if (count >= 2 * kDepth) count -= kDepth;
      ++count;
    }
    T previous(std::size_t n) const { return values[(count - 1 - n) % kDepth]; }
  };

  struct Token {
    std::size_t start = 0, length = 0;
    Key spelling = 0, shape = 0;  // name class, or the literal operator
  };
  struct Offer {
    std::size_t start, length;
    float weight;
    Byte stop;
  };
  struct Suggestion {
    float weight;
    Byte byte;
  };

  // The current prefix of bits can exclude most candidates. Weight their
  // remaining votes according to how helpful they have been at this position,
  // for this kind of word and at the current confidence of the main model.
  struct Signal {
    struct Weight {
      float value = 0, squares = 4;
    };
    static constexpr std::size_t kFactors = 12;
    std::array<Weight, 1024> weights{};
    std::array<Key, kFactors> keys{};
    std::array<Suggestion, kOffers> hints{};
    std::size_t count = 0;
    float vote = 0, sign = 0;

    float correct(Key prefix, Key shift, Key role, float odds) {
      // Defer pruning until a bit actually uses the votes. A confident
      // main prediction may skip several consecutive bits of this byte.
      float yes = 0, no = 0;
      std::size_t kept = 0;
      // Remove the leading marker bit, leaving the entire known prefix.
      const Key wanted = prefix ^ (128u >> shift);
      for (std::size_t i = 0; i < count; ++i) {
        const auto [weight, c] = hints[i];
        if ((static_cast<Key>(c) >> (shift + 1)) != wanted) continue;
        hints[kept++] = hints[i];
        if (c & (1u << shift))
          yes += weight;
        else
          no += weight;
      }
      count = kept;
      if (!count) return 0;
      const Key confidence = std::min(7u, static_cast<Key>(std::abs(odds)));
      const Key depth = static_cast<Key>(std::bit_width(count));
      vote = (yes - no) / (yes + no + 0.4f);
      sign = odds >= 0 ? 1.0f : -1.0f;
      const Key agree = vote * sign > 0 ? 1u : 0u;
      keys = {0,
              1 + confidence,
              10 + role,
              32 + depth,
              48 + shift,
              64 + prefix,
              320 + role * 8 + confidence,
              408 + role * 8 + shift,
              500 + depth * 8 + confidence,
              600 + role * 2 + agree,
              640 + confidence * 2 + agree,
              700 + prefix};
      float amount = 0;
      for (std::size_t i = 0; i < kFactors; ++i) amount += weights[keys[i]].value * (i < 9 ? vote : sign);
      return amount;
    }

    void learn(float error) {
      // The first nine terms all use the same vote. The last three use the sign.
      const float voteError = error * vote, signError = error * sign;
      const float voteSquare = voteError * voteError, signSquare = signError * signError;
      const float voteStep = .025f * voteError, signStep = .025f * signError;
      for (std::size_t i = 0; i < kFactors; ++i) {
        auto& w = weights[keys[i]];
        w.squares += i < 9 ? voteSquare : signSquare;
        w.value += (i < 9 ? voteStep : signStep) / std::sqrt(w.squares);
      }
    }
  };

  // Each earlier occurrence ends at a known token. Record the 4, 8 and
  // 12-token patterns that led to it, ignoring the spelling of names.
  template <typename Visit>
  void patterns(const Visit& visit) {
    Key pattern = 0;
    for (std::size_t n = 1; n <= std::min(kWindow, next_ - fileStart_); ++n) {
      pattern = append(pattern, tokens_[(next_ - n) % kTokens].shape);
      if (n % 4) continue;
      const Key id = key(0, pattern, static_cast<Key>(n));
      visit(patterns_[id >> 16], id, n);
    }
  }

  void record(Token token) {
    patterns([&](List<std::size_t>& list, Key id, std::size_t) {
      if (list.id != id) {
        list.id = id;
        list.count = 0;
      }
      list.push(next_);
    });
    tokens_[next_++ % kTokens] = token;
    older_ = recent_;
    recent_ = token.spelling;
  }

  void prepareOffers(ByteView past) {
    sizes_ = {};
    patterns([&](const List<std::size_t>& list, Key id, std::size_t n) {
      if (list.id != id) return;
      const auto count = std::min<std::size_t>(list.count, kDepth);
      for (std::size_t i = 0; i < count; ++i) {
        const auto at = list.previous(i);
        if (at < n || next_ - at > kTokens - n) continue;
        const auto& source = tokens_[at % kTokens];
        const float weight = static_cast<float>(n / 4) / static_cast<float>(i + 1);
        // A name is recorded only after the separator following it is known.
        const Byte stop = source.shape <= 4 ? past[source.start + source.length] : 0;
        offers_[0][sizes_[0]++] = {source.start, source.length, weight, stop};
        if (source.shape > 4) continue;
        for (std::size_t j = 1; j <= n; ++j) {
          const auto& then = tokens_[(at - j) % kTokens];
          const auto& now = tokens_[(next_ - j) % kTokens];
          if (then.shape > 4 || now.shape > 4 || then.spelling != source.spelling) continue;
          if (then.spelling != now.spelling) offers_[1][sizes_[1]++] = {now.start, now.length, weight, stop};
          break;
        }
      }
    });
  }

 public:
  TokenCorrection() : tables_(kSlots * kLists), tokens_(kTokens), patterns_(kSlots) {}

  void beginFile(std::size_t offset) {
    state_ = {};
    state_.file = static_cast<Key>(offset);
    fileStart_ = next_;
    recent_ = older_ = 0;
  }

  void beginByte(ByteView past) {
    if (!state_.length) prepareOffers(past);
    for (std::size_t j = 0; j < sizes_.size(); ++j) {
      auto& signal = signals_[kLists + j];
      signal.count = 0;
      for (std::size_t i = 0; i < sizes_[j]; ++i) {
        const auto& offer = offers_[j][i];
        const Byte c = state_.length < offer.length ? past[offer.start + state_.length] : offer.stop;
        if (c) signal.hints[signal.count++] = {offer.weight, c};
      }
    }
    const auto& s = state_;
    const std::array<Key, kLists> ids = {key(2, s.part, 0),
                                         key(33, s.separators, s.runs),
                                         key(46, s.style & 255, s.part),
                                         key(47, s.style & 255, s.word),
                                         key(14, s.word, append(recent_, older_)),
                                         key(39, s.part, s.file)};
    for (std::size_t j = 0; j < kLists; ++j) {
      auto& list = tables_[j * kSlots + (ids[j] >> 16)];
      if (list.id != ids[j]) {
        list.id = ids[j];
        list.count = 0;
      }
      lists_[j] = &list;
      auto& signal = signals_[j];
      signal.count = std::min<std::size_t>(list.count, kDepth);
      for (std::size_t i = 0; i < signal.count; ++i)
        signal.hints[i] = {1.0f / (1.0f + 0.2f * static_cast<float>(i)), list.previous(i)};
    }
    prefix_ = 1;
    shift_ = 7;
  }

  BitProbability32 predict(BitProbability32 main) {
    prediction_ = static_cast<float>(static_cast<double>(main) / 4294967296.0);
    active_ = prediction_ > 0.0001f && prediction_ < 0.9999f;
    if (!active_) return main;
    const float odds = stretch(prediction_);
    float correction = 0;
    const Key role = state_.role();
    for (auto& signal : signals_)
      if (signal.count) correction += signal.correct(prefix_, shift_, role, odds);
    prediction_ = squash(std::clamp(odds + correction, -15.0f, 15.0f));
    return static_cast<BitProbability32>(static_cast<double>(prediction_) * 4294967296.0);
  }

  void learn(int bit) {
    if (active_) {
      const float error = static_cast<float>(bit) - prediction_;
      for (auto& signal : signals_)
        if (signal.count) signal.learn(error);
    }
    prefix_ = prefix_ * 2 + static_cast<Key>(bit);
    if (shift_) --shift_;
  }

  void endByte(ByteView past) {
    const Byte c = past.back();
    for (auto* list : lists_) list->push(c);
    if (name(c)) {
      // Only candidates still matching the whole prefix can contribute again.
      for (std::size_t j = 0; j < sizes_.size(); ++j) {
        std::size_t kept = 0;
        for (std::size_t i = 0; i < sizes_[j]; ++i) {
          const auto& offer = offers_[j][i];
          if (state_.length < offer.length && past[offer.start + state_.length] == c)
            offers_[j][kept++] = offer;
        }
        sizes_[j] = kept;
      }
    } else {
      const auto at = past.size() - 1;
      if (state_.length) record({at - state_.length, state_.length, state_.word, state_.shape});
      if (c > ' ') record({at, 1, c, c});
    }
    state_.take(c);
  }

 private:
  State state_;
  Key recent_ = 0, older_ = 0;
  std::size_t next_ = 0, fileStart_ = 0;
  Array<List<Byte>> tables_;
  Array<Token> tokens_;
  Array<List<std::size_t>> patterns_;
  std::array<List<Byte>*, kLists> lists_{};
  std::array<Signal, kLists + 2> signals_{};
  std::array<std::array<Offer, kOffers>, 2> offers_{};
  std::array<std::size_t, 2> sizes_{};
  Key prefix_ = 1, shift_ = 7;
  bool active_ = false;
  float prediction_ = 0.5f;
};

}  // namespace silpack::text
