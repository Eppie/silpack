#include "files/dickens/word_cache.h"

#include <algorithm>
#include <bit>
#include <cmath>

#include "core/hash.h"
#include "core/model/logistic.h"

namespace silpack::dickens {
namespace {
unsigned level(unsigned x) { return static_cast<unsigned>(std::bit_width(x)); }
float fading(unsigned gap, float horizon) {
  return exponential(-std::min(40.0f, static_cast<float>(gap) / horizon));
}
constexpr float kFloor = 1e-7f;
}  // namespace

void WordCache::next(std::uint64_t identity, std::size_t group) {
  ++time_;
  std::copy_backward(history_.begin(), history_.end() - 1, history_.end());
  history_[0] = identity;
  previousGroup_ = group;
  sentence_ = false;
  chances_.fill(0);
}

void WordCache::separator(std::uint8_t byte) {
  if (byte == '"') quoted_ = !quoted_;
  if (byte == '\n') {
    quoted_ = false;
    ++paragraph_;
  }
  if (byte == '.' || byte == '!' || byte == '?' || byte == '\n') sentence_ = true;
  chances_.fill(0);
}

void WordCache::forecast(std::size_t group, bool capital, std::span<const float> network) {
  group_ = group;
  capital_ = capital;
  const Group& g = groups_[group];
  const std::size_t n = g.words.size();
  features_.resize(n + 1);
  probabilities_.resize(n + 1);
  affinity_.assign(n, 0);
  for (unsigned j = 0; j < stored_; ++j) {
    const auto anchor = anchors_[j];
    const Word& word = groups_[anchor.group].words[anchor.item];
    const unsigned count = std::min(kNeighbors, word.associations);
    const float strength = 256.0f / ((12.0f + static_cast<float>(count)) * (1.0f + static_cast<float>(j)));
    for (unsigned k = 0; k < count; ++k) {
      const Link link = word.neighbors[k];
      if (link.group == group) affinity_[link.item] += strength;
    }
  }
  const auto& h = history_;
  keys_ = {hashOf({group, 0, h[0]}),
           hashOf({group, 1, h[1]}),
           hashOf({group, 2, h[2]}),
           hashOf({group, 3, h[3]}),
           hashOf({group, 4, h[0], h[1]}),
           hashOf({group, 5, previousGroup_}),
           hashOf({group, 6, h[1], previousGroup_})};
  for (std::size_t i = 0; i < n; ++i) {
    const Word& w = g.words[i];
    const unsigned age = time_ - w.last;
    const unsigned a = level(age), c = level(w.count);
    const unsigned cap = w.capitals * 5 / w.count;
    const unsigned quote = w.quoted * 5 / w.count;
    const float recent = w.recent * fading(age, 100);
    const float chapter = w.chapter * fading(age, 6000);
    const auto r = level(static_cast<unsigned>(recent * 4));
    const auto t = level(static_cast<unsigned>(chapter * 4));
    const auto style = static_cast<unsigned>(capital_) * 2 + sentence_;
    const unsigned affinity = level(static_cast<unsigned>(affinity_[i] * 8));
    const unsigned name = 8 * w.names / (w.ordinary + 1);
    const unsigned beginning = 8 * w.beginning / w.count;
    const unsigned p = level(paragraph_ - w.paragraph);
    const unsigned u = level(static_cast<unsigned>(w.story * fading(age, 125000) * 4));
    features_[i] = {1 + c,
                    32 + a,
                    64 + level(w.gap) * 32 + a,
                    1100 + c * 32 + a,
                    2200 + style * 256 + cap * 32 + c,
                    3300 + quoted_ * 256 + quote * 32 + c,
                    3900 + r * 32 + c,
                    5000 + t * 32 + c,
                    6100 + t * 32 + r,
                    7200 + static_cast<unsigned>(group) * 32 + a,
                    9300 + static_cast<unsigned>(group) * 32 + c,
                    11400 + style * 256 + cap * 32 + a,
                    64000 + c * 32 + affinity,
                    65100 + a * 32 + affinity,
                    66200 + style * 256 + name * 32 + c,
                    67500 + sentence_ * 512 + beginning * 32 + c,
                    68600 + p * 32 + a,
                    69700 + u * 32 + c,
                    70800 + level(time_ - w.first) * 32 + c,
                    71900 + t * 32 + u};
    probabilities_[i] = 0.52f * naturalLog(float(w.count) - 0.45f) + 0.48f * naturalLog(network[i] + 1e-9f);
  }
  features_[n] = {12500, 12501 + static_cast<unsigned>(group), 12600 + level(g.total),
                  12640 + 2u * capital_ + sentence_, 12650 + static_cast<unsigned>(quoted_)};
  probabilities_[n] =
      0.52f * naturalLog(1.0f + static_cast<float>(g.singletons)) + 0.48f * naturalLog(network[n] + 1e-9f);
  // Only visit the words actually observed after each context.
  for (unsigned j = 0; j < kSources; ++j) {
    const auto it = followers_.find(keys_[j]);
    if (it == followers_.end()) continue;
    const unsigned support = std::min(12u, level(static_cast<unsigned>(it->second.size())));
    for (const auto& f : it->second) {
      if (f.item >= n) continue;
      const unsigned count = std::min(12u, level(f.count));
      const unsigned frequency = std::min(16u, level(g.words[f.item].count));
      features_[f.item][20 + j] = 13000 + j * 7000 + support * 512 + count * 32 + frequency;
    }
  }
  float highest = -1e6f;
  for (std::size_t i = 0; i <= n; ++i) {
    for (unsigned index : features_[i]) probabilities_[i] += weights_[index].value;
    highest = std::max(highest, probabilities_[i]);
  }
  float sum = 0;
  for (float& p : probabilities_) {
    p = exponential(std::max(p - highest, -40.0f));
    sum += p;
  }
  for (float& p : probabilities_) p /= sum;
  chances_.fill(kFloor);
  for (std::size_t i = 0; i < n; ++i)
    chances_[i < kShortNumbers ? kCodeStart + i : 0xc0 + (i - kShortNumbers) / 128] += probabilities_[i];
  for (unsigned letter = 'a'; letter <= 'z'; ++letter) chances_[letter] += probabilities_[n] / 26.0f;
}

void WordCache::selectBlock(std::size_t block) {
  chances_.fill(kFloor);
  const std::size_t start = kShortNumbers + block * 128;
  for (std::size_t i = start; i < std::min(start + 128, probabilities_.size() - 1); ++i)
    chances_[kCodeStart + i - start] += probabilities_[i];
}

void WordCache::learn(std::size_t item) {
  for (std::size_t i = 0; i < probabilities_.size(); ++i) {
    const float error = (i == item ? 1.0f : 0.0f) - probabilities_[i];
    if (std::abs(error) < 1e-5f) continue;
    for (const auto index : features_[i]) {
      if (!index) continue;
      Weight& w = weights_[index];
      w.squares = std::min(1500.0f, w.squares + error * error);
      w.value += 0.16f * error / std::sqrt(1.0f + w.squares);
    }
  }
  Group& g = groups_[group_];
  ++g.total;
  if (item == g.words.size()) g.words.emplace_back();
  Word& w = g.words[item];
  if (w.count == 0) ++g.singletons;
  if (w.count == 1) --g.singletons;
  if (w.count == 0) w.first = time_;
  ++w.count;
  w.paragraph = paragraph_;
  w.beginning += sentence_;
  w.ordinary += !sentence_;
  w.names += !sentence_ && capital_;
  if (w.count < 12 + time_ / 1000) {
    const Link here{static_cast<unsigned>(group_), static_cast<unsigned>(item)};
    for (unsigned j = 0; j < stored_; ++j) {
      const Link other = anchors_[j];
      if (other.group == here.group && other.item == here.item) continue;
      w.connect(other);
      groups_[other.group].words[other.item].connect(here);
    }
    if (stored_ < kAnchors) ++stored_;
    std::copy_backward(anchors_.begin(), anchors_.end() - 1, anchors_.end());
    anchors_[0] = here;
  }
  w.capitals += capital_;
  w.quoted += quoted_;
  w.gap = time_ - w.last;
  w.last = time_;
  w.story = w.story * fading(w.gap, 125000) + 1;
  w.recent = w.recent * fading(w.gap, 100) + 1;
  w.chapter = w.chapter * fading(w.gap, 6000) + 1;
  for (auto key : keys_) {
    List& list = followers_[key];
    auto found = std::ranges::find(list, item, &Follower::item);
    if (found == list.end())
      list.push_back({static_cast<unsigned>(item), 1});
    else
      ++found->count;
  }
  chances_.fill(0);
}
}  // namespace silpack::dickens
