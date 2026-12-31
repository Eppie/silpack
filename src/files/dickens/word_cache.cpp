#include "files/dickens/word_cache.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <limits>

#include "core/hash.h"
#include "core/model/stretch_squash.h"

namespace silpack::dickens {
namespace {
unsigned level(unsigned x) { return static_cast<unsigned>(std::bit_width(x)); }
float fading(unsigned gap, float horizon) {
  return exponential(-std::min(40.0f, static_cast<float>(gap) / horizon));
}
constexpr float kFloor = 1e-9f;
}  // namespace

void WordCache::next(std::uint64_t identity, std::size_t group) {
  ++time_;
  breaks_ = 0;
  std::copy_backward(history_.begin(), history_.end() - 1, history_.end());
  history_[0] = identity;
  previousGroup_ = group;
  sentence_ = false;
  probabilities_.fill(0);
}

void WordCache::separator(std::uint8_t byte) {
  if (byte == '"') quoted_ = !quoted_;
  if (byte == '\n') {
    quoted_ = false;
    ++paragraph_;
    // Long stretches of blank lines often separate stories or chapters.
    if (++breaks_ == 5) ++book_;
  }
  if (byte == '.' || byte == '!' || byte == '?' || byte == '\n') sentence_ = true;
  probabilities_.fill(0);
}

void WordCache::forecast(std::size_t group, bool capital, std::span<const float> network) {
  group_ = group;
  capital_ = capital;
  const Group& g = groups_[group];
  const std::size_t n = g.words.size();
  features_.resize(n + 1);
  wordProbabilities_.resize(n + 1);
  affinity_.assign(n, 0);
  for (unsigned j = 0; j < stored_; ++j) {
    const auto anchor = anchors_[j];
    const Neighbors& word = groups_[anchor.group].links[anchor.item];
    const unsigned count = std::min(kNeighbors, word.associations);
    const float strength =
        512.0f / ((20.0f + static_cast<float>(count)) * (1.0f + 0.4f * static_cast<float>(j)));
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
    const unsigned freq = level(static_cast<unsigned>(w.count * 2048.0f / (time_ - w.first + 1)));
    // Compare the current gap with the usual interval between occurrences.
    const double relativeGap = age * static_cast<double>(w.count) * 256 / (time_ + 1);
    const unsigned burst =
        level(static_cast<unsigned>(std::min<double>(relativeGap, std::numeric_limits<unsigned>::max())));
    const unsigned names = level(w.names);
    const unsigned profile = w.inBook == book_ ? level(w.thisBook) : 0;
    const unsigned local = std::min(15u, level(static_cast<unsigned>(65536.0f * network[i])));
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
                    71900 + t * 32 + u,
                    73000 + c * 32 + burst,
                    74100 + freq * 32 + a,
                    75200 + c * 32 + profile,
                    76300 + profile * 32 + a,
                    77400 + style * 512 + names * 16 + level(w.ordinary),
                    79500 + style * 1024 + cap * 32 + profile,
                    83600 + level(w.paragraphs) * 32 + c,
                    84700 + level(w.longest) * 32 + a,
                    85800 + c * 32 + local,
                    86900 + local * 32 + a,
                    88000 + local * 32 + affinity,
                    89100 + level(time_ - w.first) * 32 + a};
    wordProbabilities_[i] =
        0.52f * naturalLog(float(w.count) - 0.45f) + 0.48f * naturalLog(network[i] + 1e-9f);
  }
  // This class holds words seen exactly twice. Keep a small chance for other streams.
  if (group == kLiteralClass - 1) {
    for (std::size_t i = 0; i < n; ++i)
      if (g.words[i].count >= 2) wordProbabilities_[i] -= 20;
  }
  features_[n] = {12500, 12501 + static_cast<unsigned>(group), 12600 + level(g.total),
                  12640 + 2u * capital_ + sentence_, 12650 + static_cast<unsigned>(quoted_)};
  wordProbabilities_[n] =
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
      features_[f.item][kCommon + j + kSources] = 91000 + j * 1024 + level(time_ - f.time) * 32 + frequency;
      features_[f.item][kCommon + j] = 13000 + j * 7000 + support * 512 + count * 32 + frequency;
    }
  }
  float highest = -1e6f;
  for (std::size_t i = 0; i <= n; ++i) {
    // Contexts with no previous follower have the reserved zero index.
    const auto& feat = features_[i];
    float s = wordProbabilities_[i];
    for (std::size_t j = 0; j < kCommon; ++j) s += weights_[feat[j]].value;
    for (std::size_t j = kCommon; j < kInputs; ++j)
      if (feat[j]) s += weights_[feat[j]].value;
    wordProbabilities_[i] = s;
    highest = std::max(highest, wordProbabilities_[i]);
  }
  float sum = 0;
  for (float& p : wordProbabilities_) {
    p = exponential(std::max(p - highest, -40.0f));
    sum += p;
  }
  for (float& p : wordProbabilities_) p /= sum;
  probabilities_.fill(kFloor);
  for (std::size_t i = 0; i < n; ++i)
    probabilities_[i < kShortNumbers ? kCodeStart + i : 0xc0 + (i - kShortNumbers) / 128] +=
        wordProbabilities_[i];
  for (unsigned letter = 'a'; letter <= 'z'; ++letter)
    probabilities_[letter] += wordProbabilities_[n] / 26.0f;
}

void WordCache::selectBlock(std::size_t block) {
  probabilities_.fill(kFloor);
  const std::size_t start = kShortNumbers + block * 128;
  for (std::size_t i = start; i < std::min(start + 128, wordProbabilities_.size() - 1); ++i)
    probabilities_[kCodeStart + i - start] += wordProbabilities_[i];
}

void WordCache::learn(std::size_t item) {
  for (std::size_t i = 0; i < wordProbabilities_.size(); ++i) {
    const float error = (i == item ? 1.0f : 0.0f) - wordProbabilities_[i];
    if (std::abs(error) < 1e-5f) continue;
    for (const auto index : features_[i]) {
      if (!index) continue;
      Weight& w = weights_[index];
      w.squares = std::min(1500.0f, w.squares + error * error);
      w.value += 0.13f * error / std::sqrt(1.0f + w.squares);
    }
  }
  Group& g = groups_[group_];
  ++g.total;
  if (item == g.words.size()) {
    g.words.emplace_back();
    g.links.emplace_back();
  }
  Word& w = g.words[item];
  if (w.count == 0) ++g.singletons;
  if (w.count == 1) --g.singletons;
  if (w.count == 0) w.first = time_;
  if (w.inBook != book_) {
    w.inBook = book_;
    w.thisBook = 0;
  }
  ++w.thisBook;
  if (w.count) w.longest = std::max(w.longest, time_ - w.last);
  w.paragraphs += w.paragraph != paragraph_;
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
      g.links[item].connect(other);
      groups_[other.group].links[other.item].connect(here);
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
      list.push_back({time_, static_cast<unsigned>(item), 1});
    else
      ++found->count, found->time = time_;
  }
  probabilities_.fill(0);
}
}  // namespace silpack::dickens
