#include "files/dickens/word_classes.h"

#include <algorithm>
#include <cmath>
#include <numeric>
#include <tuple>
#include <utility>

namespace silpack::dickens {
namespace {

constexpr int kRounds = 9;
// Ranking a word requires scoring its whole class. Penalize the expected
// number of comparisons as well as the log loss of the class pairs.
constexpr double kComparisonCost = 0.00006;
// Count once-only and twice-used words separately from the learned classes.
constexpr std::size_t kRare = 2;

// x log x, the building block of the likelihood of the text under a model of class pairs.
double xlogx(double x) { return x > 0 ? x * std::log(x) : 0.0; }

// Assign common prefixes to classes that follow the same words. One round
// pairs leaves, the next pairs those pairs, and so on. Only the encoder
// needs this order. The decoder learns the resulting codes on first use.
void orderClasses(std::vector<std::uint8_t>& classes, const std::vector<double>& pairs,
                  const std::vector<double>& counts, std::size_t first, std::size_t limit) {
  if (limit - first < 2) return;
  struct Block {
    std::vector<std::size_t> members;
    std::vector<double> incoming;
    double total;
  };
  std::vector<Block> blocks;
  for (std::size_t i = first; i < limit; ++i) {
    Block b{{i}, {}, counts[i]};
    for (std::size_t j = 0; j < counts.size(); ++j) b.incoming.push_back(pairs[j * counts.size() + i]);
    blocks.push_back(std::move(b));
  }
  const auto mergeCost = [](double a, double b) { return xlogx(a + b) - xlogx(a) - xlogx(b); };
  while (blocks.size() > 1) {
    // Price each merge by the increase in log loss per occurrence.
    std::vector<std::tuple<double, std::size_t, std::size_t>> costs;
    for (std::size_t i = 0; i < blocks.size(); ++i) {
      for (std::size_t j = i + 1; j < blocks.size(); ++j) {
        const auto &x = blocks[i], &y = blocks[j];
        double loss = mergeCost(x.total, y.total);
        for (std::size_t k = 0; k < counts.size(); ++k) loss -= mergeCost(x.incoming[k], y.incoming[k]);
        costs.emplace_back(loss / std::max(x.total + y.total, 1.0), i, j);
      }
    }
    std::sort(costs.begin(), costs.end());
    std::vector<Block> next;
    std::vector<bool> paired(blocks.size());
    for (const auto& [cost, i, j] : costs) {
      if (paired[i] || paired[j]) continue;
      paired[i] = paired[j] = true;
      if (blocks[i].total < blocks[j].total) std::swap(blocks[i], blocks[j]);
      Block& x = blocks[i];
      const Block& y = blocks[j];
      x.members.insert(x.members.end(), y.members.begin(), y.members.end());
      for (std::size_t k = 0; k < counts.size(); ++k) x.incoming[k] += y.incoming[k];
      x.total += y.total;
      next.push_back(std::move(x));
    }
    for (std::size_t i = 0; i < blocks.size(); ++i)
      if (!paired[i]) next.push_back(std::move(blocks[i]));
    blocks = std::move(next);
  }
  std::vector<std::uint8_t> number(limit);
  std::size_t position = first;
  for (auto i : blocks.front().members) number[i] = static_cast<std::uint8_t>(position++);
  for (auto& c : classes) {
    if (c >= first && c < limit) c = number[c];
  }
}

}  // namespace

// This is the exchange algorithm: each word in turn moves to the class that makes the text
// most likely, given how often each class follows each other class. Only the compressor runs
// it, so it may use the math library.
std::vector<std::uint8_t> clusterWordsByExchange(const std::vector<std::uint32_t>& words,
                                                 std::size_t vocabulary, std::size_t classes,
                                                 std::size_t singles) {
  std::vector<double> counts(vocabulary);
  for (const std::uint32_t w : words) ++counts[w];
  std::vector<std::uint32_t> byCount(vocabulary);
  std::iota(byCount.begin(), byCount.end(), 0);
  std::stable_sort(byCount.begin(), byCount.end(), [&](std::uint32_t a, std::uint32_t b) { return counts[a] > counts[b]; });

  const std::size_t all = classes + singles;
  const std::size_t fixed = std::min(kRare, classes - 1);
  const std::size_t learned = classes - fixed;
  std::vector<std::uint8_t> classOf(vocabulary);
  for (std::size_t rank = 0; rank < vocabulary; ++rank) {
    const auto word = byCount[rank];
    const auto count = static_cast<std::size_t>(counts[word]);
    std::size_t group = rank % learned;
    if (rank < singles) {
      group = classes + rank;
    } else if (count > 0 && count <= fixed) {
      group = classes - count;
    }
    classOf[word] = static_cast<std::uint8_t>(group);
  }

  // The neighbors of each word, with how often they follow or precede it.
  std::vector<std::vector<std::pair<std::uint32_t, std::uint32_t>>> after(vocabulary), before(vocabulary);
  {
    std::vector<std::pair<std::uint64_t, std::uint32_t>> pairs;
    pairs.reserve(words.size());
    for (std::size_t i = 0; i + 1 < words.size(); ++i) pairs.push_back({std::uint64_t{words[i]} << 32 | words[i + 1], 0});
    std::sort(pairs.begin(), pairs.end());
    for (std::size_t i = 0; i < pairs.size();) {
      std::size_t j = i;
      while (j < pairs.size() && pairs[j].first == pairs[i].first) ++j;
      const auto first = static_cast<std::uint32_t>(pairs[i].first >> 32);
      const auto second = static_cast<std::uint32_t>(pairs[i].first);
      const auto n = static_cast<std::uint32_t>(j - i);
      after[first].push_back({second, n});
      before[second].push_back({first, n});
      i = j;
    }
  }

  std::vector<double> pairCounts(all * all), classCounts(all);
  for (std::size_t i = 0; i + 1 < words.size(); ++i) ++pairCounts[classOf[words[i]] * all + classOf[words[i + 1]]];
  for (std::size_t w = 0; w < vocabulary; ++w) classCounts[classOf[w]] += counts[w];

  // The exchange loop repeatedly asks for x log(x) at the same integer
  // counts. Keep a bounded table and evaluate larger counts directly.
  std::vector<double> costs(std::min<std::size_t>(words.size(), 262144) + 1);
  for (std::size_t i = 1; i < costs.size(); ++i) costs[i] = xlogx(static_cast<double>(i));
  const auto cost = [&](double count) {
    const auto index = static_cast<std::size_t>(count);
    return index < costs.size() ? costs[index] : xlogx(count);
  };
  std::vector<std::size_t> neighbors;
  std::vector<double> members(all);
  for (auto group : classOf) ++members[group];
  std::vector<double> toAfter(all), toBefore(all);
  for (int round = 0; round < kRounds; ++round) {
    for (std::size_t rank = singles; rank < vocabulary; ++rank) {
      const std::uint32_t w = byCount[rank];
      if (counts[w] <= static_cast<double>(fixed)) break;
      std::fill(toAfter.begin(), toAfter.end(), 0.0);
      std::fill(toBefore.begin(), toBefore.end(), 0.0);
      double self = 0.0;
      for (const auto [v, n] : after[w]) (v == w ? self : toAfter[classOf[v]]) += n;
      for (const auto [v, n] : before[w]) {
        if (v != w) toBefore[classOf[v]] += n;
      }
      const auto move = [&](std::size_t c, double sign) {
        for (std::size_t d = 0; d < all; ++d) {
          pairCounts[c * all + d] += sign * toAfter[d];
          pairCounts[d * all + c] += sign * toBefore[d];
        }
        pairCounts[c * all + c] += sign * self;
        classCounts[c] += sign * counts[w];
        members[c] += sign;
      };
      move(classOf[w], -1.0);
      neighbors.clear();
      for (std::size_t d = 0; d < all; ++d) {
        if (toBefore[d] > 0 || toAfter[d] > 0) neighbors.push_back(d);
      }
      double bestGain = -1e300;
      std::size_t best = 0;
      for (std::size_t c = 0; c < learned; ++c) {
        double gain = 0.0;
        for (const auto d : neighbors) {
          if (d == c) continue;
          if (toAfter[d] > 0) gain += cost(pairCounts[c * all + d] + toAfter[d]) - cost(pairCounts[c * all + d]);
          if (toBefore[d] > 0) gain += cost(pairCounts[d * all + c] + toBefore[d]) - cost(pairCounts[d * all + c]);
        }
        const double within = toAfter[c] + toBefore[c] + self;
        gain += cost(pairCounts[c * all + c] + within) - cost(pairCounts[c * all + c]);
        gain -= 2.0 * (cost(classCounts[c] + counts[w]) - cost(classCounts[c]));
        // Adding one member increases the cost on old occurrences as well as
        // adding the new word's own occurrences. The constant term cancels.
        gain -= kComparisonCost * (classCounts[c] + members[c] * counts[w]);
        if (gain > bestGain) {
          bestGain = gain;
          best = c;
        }
      }
      classOf[w] = static_cast<std::uint8_t>(best);
      move(best, 1.0);
    }
  }
  // Keep literal and twice-used words at their reserved codes.
  orderClasses(classOf, pairCounts, classCounts, 0, learned);
  orderClasses(classOf, pairCounts, classCounts, classes, all);
  return classOf;
}

}  // namespace silpack::dickens
