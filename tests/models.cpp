#include "suite.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <random>
#include <span>
#include <string_view>

#include "core/array.h"
#include "core/lcg32.h"
#include "core/model/adaptive_probability_map.h"
#include "core/model/byte_network.h"
#include "core/model/context_predictor.h"
#include "core/model/dense_layer.h"
#include "core/model/forecast_calibration.h"
#include "core/model/gru_predictor.h"
#include "core/model/match_model.h"
#include "core/model/mixer_layer.h"
#include "core/model/prefix_probability_tree.h"
#include "core/model/replay_network.h"
#include "core/symbols/context_mixing_symbol_model.h"
#include "core/symbols/value_history.h"
#include "symbols.h"

namespace tests {
namespace {

using silpack::Bytes;

bool lcg32Sequence() {
  std::uint32_t state = 12345;
  for (const auto expected : {87628868u, 71072467u, 2332836374u, 2726892157u}) {
    state = silpack::nextLcg32(state);
    if (state != expected) return false;
  }
  return true;
}

bool sharedMatches() {
  using silpack::MatchModel;
  MatchModel first(5, 1), second(5, 1);
  std::array<MatchModel*, 2> streams{&first, &second};
  Bytes a, b;
  const auto add = [](MatchModel& model, Bytes& bytes, std::string_view text) {
    for (char c : text) {
      bytes.push_back(static_cast<std::uint8_t>(c));
      model.next(bytes);
    }
  };
  add(first, a, "prefix");
  add(second, b, "prefix");
  MatchModel::share(streams);
  add(first, a, "abcd");
  for (auto* stream : streams) stream->publish();
  add(first, a, "efghi");
  add(second, b, "abcde");
  if (second.expectedByte()) return false;  // first has not published the continuation
  for (auto* stream : streams) stream->publish();
  add(second, b, "f");
  if (second.expectedByte() != 'g') return false;
  add(second, b, "gh");
  if (second.expectedByte() != 'i') return false;
  add(second, b, "i");
  return !second.expectedByte();
}

bool sharedCounters() {
  using silpack::ContextPredictor;
  ContextPredictor first(false, 10), second(false, 10);
  auto common = ContextPredictor::sharedTable(12);
  first.share(common);
  second.share(common);
  const auto begin = [](ContextPredictor& model, std::uint64_t key) {
    model.setContext(key);
    model.beginByte();
  };
  const auto finish = [](ContextPredictor& model, std::uint8_t byte) {
    std::uint32_t partial = 1;
    float probabilities[ContextPredictor::kInputs];
    for (int shift = 7; shift >= 0; --shift) {
      const auto bit = (byte >> shift) & 1;
      model.predict(partial, probabilities);
      model.update(bit);
      partial = partial * 2 + static_cast<std::uint32_t>(bit);
    }
    model.endByte(byte);
  };
  begin(first, 17);
  finish(first, 'a');
  begin(first, 21);
  begin(second, 42);
  // A block ends after the predictor has already started the first byte of the next one.
  first.publish();
  second.publish();
  finish(first, 'b');
  finish(second, 'c');
  begin(second, 17);
  if (!second.seenBefore()) return false;
  finish(second, 'a');
  begin(first, 42);
  if (first.seenBefore()) return false;
  first.publish();
  second.publish();
  begin(second, 21);
  return second.seenBefore();
}

// Extending a window by steps with no loss leaves its gradients unchanged.
// The extension shifts the boundaries between batches when going backward.
bool partialGradientBatch() {
  using silpack::GruPredictor;
  GruPredictor a({.tokenCount = 16, .hiddenSize = 32, .bpttWindow = 11});
  GruPredictor b({.tokenCount = 16, .hiddenSize = 32, .bpttWindow = 16});
  const auto outA = a.addOutputHead(7), outB = b.addOutputHead(7);
  constexpr std::array<std::uint32_t, 3> items = {0, 1, 3};
  for (std::uint32_t pass = 0; pass < 5; ++pass) {
    for (std::uint32_t i = 0; i < 11; ++i) {
      const std::array<std::uint32_t, 2> tokens = {i, (i + pass) % 16};
      a.advance(tokens);
      b.advance(tokens);
      if (!std::ranges::equal(a.forecast(outA), b.forecast(outB))) return false;
      a.learn(i % 7);
      b.learn(i % 7);
      if (!std::ranges::equal(a.predictCandidates(items), b.predictCandidates(items))) return false;
      a.updateCandidates(i % 3);
      b.updateCandidates(i % 3);
    }
    for (int i = 0; i < 5; ++i) b.advance({});
    silpack::AlignedVector<float> emptyA, emptyB;
    a.swapHiddenState(emptyA);
    b.swapHiddenState(emptyB);
  }
  return true;
}

// With zero passes the wrapper must forecast exactly like the original
// network. With replay enabled two independent runs must still agree.
bool replay() {
  const silpack::GruPredictor::Options options{.tokenCount = 256, .hiddenSize = 16, .bpttWindow = 8};
  silpack::GruPredictor plain(options);
  const auto output = plain.addOutputHead(256);
  plain.forecast(output);
  silpack::ReplayNetwork<2> once(options, 0), a(options, 2), b(options, 2);
  // Keep one model on the current stream after two training windows.
  silpack::ReplayNetwork<2> limited(options, 2, 16), noReview(options, 2, 0);
  bool changed = false;
  bool diverged = false;
  for (std::uint8_t i = 0; i < 64; ++i) {
    const std::array<std::uint32_t, 2> tokens = {i, 255u - i};
    const auto inputs = std::span(tokens).first(1 + (i & 1u));
    plain.learn(i);
    plain.advance(inputs);
    const auto expected = plain.forecast(output);
    for (auto* network : {&once, &a, &b, &limited, &noReview}) {
      network->learn(i);
      network->advance(inputs);
    }
    if (!std::ranges::equal(once.probabilities(), expected) ||
        !std::ranges::equal(a.probabilities(), b.probabilities()))
      return false;
    if (!std::ranges::equal(noReview.probabilities(), expected)) return false;
    const bool differs = !std::ranges::equal(a.probabilities(), limited.probabilities());
    if (i < 24 && differs) return false;
    diverged |= differs;
    changed |= !std::ranges::equal(a.probabilities(), expected);
  }
  return changed && diverged;
}

// Compare with sums over all values that begin with the same bits.
bool prefixProbabilityTree() {
  silpack::Array<float> probabilities(32);
  for (std::size_t i = 0; i < probabilities.size(); ++i) probabilities[i] = static_cast<float>(i * i % 7);
  silpack::PrefixProbabilityTree tree;
  tree.set(probabilities);
  for (int bits = 0; bits <= 5; ++bits) {
    for (std::uint32_t start = 0; start < 1u << bits; ++start) {
      float sum = 0;
      for (std::size_t i = 0; i < probabilities.size(); ++i)
        sum += i >> (5 - bits) == start ? probabilities[i] : 0;
      if (tree.prefixMass(1u << bits | start) != sum) return false;
    }
  }
  return true;
}

// Each alphabet takes a different number of bits. Exercise the last symbol
// and all its prefixes, as well as replacement of a context's older values.
bool fieldHistory() {
  using silpack::ValueHistory;
  constexpr std::array<std::uint64_t, 4> clues = {13, 67, 91, 127};
  for (const int bits : {1, 3, 5, 8}) {
    const std::uint32_t count = 1u << bits;
    const silpack::Array<float> forecast(count, 1.0f / static_cast<float>(count));
    ValueHistory history;
    float inputs[2]{};
    for (unsigned i = 0; i < 300; ++i) {
      history.begin(clues, forecast);
      const auto value = i < 80 ? i % count : count - 1;
      std::uint32_t prefix = 1;
      for (int left = bits; left > 0; --left) {
        history.predict(inputs, prefix);
        if (!(inputs[1] >= -1 && inputs[1] <= 1)) return false;
        if (i == 299 && !(inputs[1] > 0)) return false;
        prefix = 2 * prefix + ((value >> (left - 1)) & 1);
      }
      history.update(value);
    }
  }
  return true;
}

// Each possible byte starts a separate context. Publish the counters after one
// observation and after several, including when the upper nibble folds case.
bool packedCounters() {
  using silpack::ContextPredictor;
  for (bool fold : {false, true}) {
    const auto common = ContextPredictor::sharedTable(16, 4);
    ContextPredictor reference(fold, 16, 4);
    for (int pass = 0; pass < 4; ++pass) {
      ContextPredictor worker(fold, 16, 4);
      worker.share(common);
      for (std::uint32_t key = 0; key < 256; ++key) {
        const auto byte = static_cast<std::uint8_t>(key ^ (pass == 2 ? 32u : 0u));
        for (auto* model : {&reference, &worker}) {
          model->setContext(key);
          model->beginByte();
        }
        std::uint32_t partial = 1;
        for (int bit = 7; bit >= 0; --bit) {
          float a[ContextPredictor::kInputs], b[ContextPredictor::kInputs];
          // The counter and its trust are shared. The learned calibration of
          // the other three probabilities is local to each worker.
          if (reference.predict(partial, a) != worker.predict(partial, b) || a[0] != b[0]) return false;
          int value = (byte >> bit) & 1;
          reference.update(value);
          worker.update(value);
          partial = partial * 2 + static_cast<std::uint32_t>(value);
        }
        reference.endByte(byte);
        worker.endByte(byte);
      }
      worker.setContext(std::nullopt);
      worker.beginByte();
      worker.publish();
    }
  }
  return true;
}

bool copyPendingApmUpdate() {
  silpack::AdaptiveProbabilityMap leader(17), follower(17);
  // Use the last row, with both interpolation weights nonzero.
  const float before = leader.predict(0.375f, 16);
  follower.continueFrom(leader);
  follower.update(1);
  const float after = follower.predict(0.375f, 16);
  if (after <= before || leader.predict(0.375f, 16) != before) return false;
  leader.update(1);
  return leader.predict(0.375f, 16) == after && follower.predict(0.375f, 0) == before;
}

// Exercise both sets trained by several participants and sets used by just
// one. Publishing slices in reverse order must reproduce a serial merge.
bool sharedMixers(float feedback = 0) {
  using silpack::MixerContext;
  using silpack::MixerLayer;
  std::size_t set = 0;
  const silpack::Array<MixerContext> mixerContexts{
      {"test", 23, [&] { return set; }, MixerContext::Detail::kNone}};
  const auto make = [&] { return MixerLayer(mixerContexts, 16, 0.02f); };
  auto a = make(), b = make(), c = make(), d = make(), e = make(), f = make();
  std::array<MixerLayer*, 3> serial{&a, &b, &c}, split{&d, &e, &f};
  MixerLayer::share(serial);
  MixerLayer::share(split);
  std::array<float, 16> inputs{};
  inputs.fill(0.2f);
  const silpack::BitPosition at{};
  for (std::size_t step = 0; step < 10; ++step) {
    for (set = 0; set < 23; ++set) {
      for (std::size_t i = 0; i <= set % 3; ++i) {
        const auto participant = (i + step) % 3;
        for (auto* layer : {serial[participant], split[participant]}) {
          layer->beginByte();
          layer->mix(inputs, at);
          const int bit = static_cast<int>((step + i) % 2);
          if (feedback == 0 && layer == serial[participant])
            layer->update(inputs, bit, 0.003f);
          else
            layer->update(inputs, bit, 0.003f, 0.0f, {.feedbackFraction = feedback, .combined = 0.25f});
        }
      }
    }
    for (auto* layer : serial) layer->publish(0, 1);
    for (std::size_t i = 4; i > 0; --i)
      for (auto* layer : split) layer->publish(i - 1, 4);
    for (set = 0; set < 23; ++set) {
      a.beginByte();
      const float expected = a.mix(inputs, at)[0];
      for (auto* layer : {&b, &c, &d, &e, &f}) {
        layer->beginByte();
        if (layer->mix(inputs, at)[0] != expected) return false;
      }
    }
  }
  return true;
}

bool sharedWeights() {
  using silpack::ByteNetwork;
  using silpack::GruPredictor;
  const GruPredictor::Options options{.tokenCount = 3, .hiddenSize = 16, .bpttWindow = 4};
  ByteNetwork a(options), b(options), c(options), d(options);
  std::array<GruPredictor*, 2> serial{&a.network(), &b.network()};
  std::array<GruPredictor*, 2> split{&c.network(), &d.network()};
  for (std::uint8_t i = 0; i < 32; ++i) {
    a.next(i);
    b.next(31 - i);
    c.next(i);
    d.next(31 - i);
    if (!std::ranges::equal(a.probabilities(), c.probabilities()) ||
        !std::ranges::equal(b.probabilities(), d.probabilities()))
      return false;
    if (i % 7 == 6) {
      GruPredictor::averageParameters(serial);
      // Reversing the slices must give the same predictions as a single pass.
      for (std::size_t j = 3; j > 0; --j) GruPredictor::averageParameters(split, j - 1, 3);
      // For later blocks, an input row is shared only by streams that trained it.
      if (i == 6) {
        for (auto* network : serial) network->prepareSharing();
        for (auto* network : split) network->prepareSharing();
      }
    }
  }
  return true;
}

// A recurring instruction feature determines a field that the generic
// contexts and a biased forecast cannot reliably distinguish.
bool fieldCorrections() {
  using namespace silpack;
  const auto code = [](SymbolCoder& coder, bool correct, bool reading) {
    ContextMixingSymbolModel model({.bits = 3,
                                    .contexts = 1,
                                    .mixerContextSizes = {2},
                                    .tableBits = 10,
                                    .forecasts = 2,
                                    .correctForecast = correct});
    std::mt19937 keys(12345);
    const std::array<float, 8> biased = {0.3f, 0.1f, 0.1f, 0.1f, 0.1f, 0.1f, 0.1f, 0.1f};
    const std::array<std::span<const float>, 2> forecasts = {biased, std::span<const float>{}};
    for (std::size_t i = 0; i < 4096; ++i) {
      const std::array<std::optional<std::uint64_t>, 1> contexts = {i % 5};
      const std::array<std::size_t, 1> mixerContexts = {i % 2};
      const std::array<std::uint64_t, 1> clues = {keys() % 64};
      const auto value = static_cast<std::uint32_t>((clues[0] * 17 + 5) % 8);
      model.begin(contexts, {}, mixerContexts, forecasts, clues);
      if (coder.codeWith(model, reading ? 0 : value) != value) return false;
    }
    return true;
  };
  const auto write = [&](bool correct) {
    return encodeSymbols([&](SymbolCoder& writer) { code(writer, correct, false); });
  };
  const Bytes corrected = write(true);
  return decodeSymbols(corrected, [&](SymbolCoder& reader) { return code(reader, true, true); }) &&
         corrected.size() < write(false).size();
}

bool roleCalibration() {
  silpack::ForecastCalibration model(1);
  const auto predict = [](auto& table, std::size_t role) {
    table.begin(0.5f, 1, 0, 0, {}, {}, role, 255);
    table.consider(2.f, 1.f, 0.9f);
    return table.prediction();
  };
  // The expert is useful in one role but misleading in the other.
  for (int i = 0; i < 600; ++i) {
    const int bit = i & 1;
    const float p = predict(model, bit ? 8 : 1);
    model.learn(bit, p);
  }
  auto copy = model;
  // Beginning a byte advances the record of the preceding byte's mass.
  // Compare the copies at the same point in the stream.
  const auto high = predict(model, 8);
  if (high <= 0.8f || high != predict(copy, 8)) return false;
  model.learn(1, high);
  copy.learn(1, high);
  const auto low = predict(model, 1);
  return low < 0.2f && low == predict(copy, 1);
}

// The batch path must round each product and sum exactly like the small
// batches. Include both tile widths, partial inputs and nonzero accumulators.
bool denseBatches(std::size_t inputs, std::size_t outputs, std::size_t first) {
  constexpr std::size_t count = 32, step = 4;
  silpack::DenseLayer layer(inputs, outputs, 0.3f, 920);
  silpack::Array<float> x(count * inputs), slope(count * outputs);
  std::mt19937 generator(25);
  const auto sample = [&] { return static_cast<float>(generator() % 5001) / 2105.0f - 1.0f; };
  std::generate(x.begin(), x.end(), sample);
  std::generate(slope.begin(), slope.end(), sample);
  auto output = slope, reference = output;
  layer.forward(x.data(), output.data(), count);
  for (std::size_t e = 0; e < count; e += step)
    layer.forward(x.data() + e * inputs, reference.data() + e * outputs, step);
  if (output != reference) return false;

  silpack::Array<float> gradient(layer.parameterCount(), 0.03f);
  auto slow = gradient;
  const silpack::Range blocks{0, layer.blocks()};
  const silpack::Range rows{first, inputs};
  layer.accumulateParameterGradients(blocks, rows, x.data(), slope.data(), count, gradient.data());
  for (std::size_t e = 0; e < count; e += step)
    layer.accumulateParameterGradients(blocks, rows, x.data() + e * (inputs - first),
                                       slope.data() + e * outputs, step, slow.data());
  if (gradient != slow) return false;

  const auto width = (inputs - first) / 16 * 16;
  const silpack::Range backward{first, first + width};
  auto actual = x, expected = x;
  layer.accumulateInputGradients(backward, slope.data(), actual.data(), count);
  for (std::size_t e = 0; e < count; e += step)
    layer.accumulateInputGradients(backward, slope.data() + e * outputs, expected.data() + e * width, step);
  return actual == expected;
}

bool forecastCalibration() {
  silpack::ForecastCalibration model(1);
  // The base predictor always expects a one. When the favorite byte has
  // already been ruled out, the next bit in this fixture is instead a zero.
  const auto predict = [](auto& table, float support) {
    table.begin(0.75f, 2, 0, 0, {}, {});
    table.consider(2.0f, support, 0.9f);
    return table.prediction();
  };
  for (int i = 0; i < 1000; ++i) {
    const int bit = i & 1;
    const float p = predict(model, bit ? 0.95f : 0.02f);
    model.learn(bit, p);
  }
  auto copy = model;
  const float likely = predict(model, 0.95f);
  const float unlikely = predict(copy, 0.02f);
  return likely > 0.75f && unlikely < 0.5f && unlikely == predict(model, 0.02f);
}

}  // namespace

void testModels(Suite& suite) {
  suite.check(denseBatches(83, 64, 16) && denseBatches(48, 48, 0) && denseBatches(96, 96, 0),
              "identical dense forecasts and gradients across batch sizes");
  suite.check(lcg32Sequence(), "32-bit linear congruential sequence from seed 12345");
  suite.check(sharedMatches(), "matches across block boundaries");
  suite.check(sharedCounters(), "shared counters with a pending byte");
  suite.check(partialGradientBatch(), "recurrent gradients across partial and complete batches");
  suite.check(replay(), "repeatable review of past training windows");
  suite.check(forecastCalibration(),
              "calibration by surviving byte probability and copying the learned table");
  suite.check(roleCalibration(), "opposite forecasts in two word roles and copying the learned weights");
  suite.check(prefixProbabilityTree(), "sums of chances by leading bits");
  suite.check(fieldHistory(), "whole-value history at multiple field widths");
  suite.check(packedCounters(), "compact upper and lower nibble histories");
  suite.check(copyPendingApmUpdate(), "independent pending probability updates after copying a refiner");
  suite.check(sharedMixers(0.75f), "shared mixer weights with partial error feedback");
  suite.check(sharedMixers(), "shared mixer weights in different worker orders");
  suite.check(sharedWeights(), "weight averaging in different worker orders");
  suite.check(fieldCorrections(), "learned symbol corrections");
}

}  // namespace tests
