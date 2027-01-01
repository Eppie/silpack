#include "core/model/dense_layer.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <type_traits>

#include "core/attributes.h"
#include "core/model/apple_sme.h"
#include "core/model/float32x16.h"
#include "core/team.h"

namespace silpack {
namespace {

constexpr std::size_t kBlock = DenseLayer::kBlock;
constexpr std::size_t kTogether = 4;  // examples, or blocks of one example, that are handled at once

// The same when adding up gradients: as many as there are registers for.
#if defined(__AVX512F__)
constexpr std::size_t kInGradient = 8;
#else
constexpr std::size_t kInGradient = 4;
#endif
constexpr std::size_t kInputsAtOnce = 96;

constexpr float kBeta1 = 0.9f;
constexpr float kBeta2 = 0.995f;
constexpr float kWeightDecay = 0.1f;  // how fast weights that are not needed go to zero, times the rate
constexpr std::size_t kChunk = 8192;  // weights that one thread adjusts at a time

using Block = Float32x16;
static_assert(Block::kSize == kBlock);

#if defined(SILPACK_APPLE_SME)
// Each lane follows the same chain of fused multiply-adds as the original
// vector implementation. No splitting or regrouping of the sum.
// 16 examples, up to 3 blocks of 16 outputs in the accumulator, 4th tile for reading
// 16 inputs down each column of the example matrix.
__arm_new("za") __arm_locally_streaming
    __attribute__((target("sme"))) static void multiply16(const float* weights, const float* x, float* y,
                                                          std::size_t width, std::size_t outputs, bool add) {
  const auto all = svptrue_b32();
  const std::size_t stride = (width + std::size_t(!add)) * 16;
  const bool third = outputs % 48 == 0;
  for (std::size_t b = 0; b < outputs; b += third ? 48u : 32u) {
    if (add) {
      for (unsigned j = 0; j < 16; ++j) {
        svld1_hor_za32(0, j, all, y + j * outputs + b);
        svld1_hor_za32(1, j, all, y + j * outputs + b + 16);
        if (third) svld1_hor_za32(2, j, all, y + j * outputs + b + 32);
      }
    } else
      svzero_za();
    const float* w = weights + (b / 16) * stride;
    for (std::size_t i = 0; i < width; i += 16) {
      const auto valid = svwhilelt_b32(static_cast<std::uint64_t>(i), static_cast<std::uint64_t>(width));
      for (unsigned j = 0; j < 16; ++j) svld1_hor_za32(3, j, valid, x + j * width + i);
      for (unsigned j = 0; j < 16 && i + j < width; ++j) {
        const auto values = svread_ver_za32_f32_m(svdup_f32(0), all, 3, j);
        svmopa_za32_f32_m(0, all, all, values, svld1_f32(all, w));
        svmopa_za32_f32_m(1, all, all, values, svld1_f32(all, w + stride));
        if (third) svmopa_za32_f32_m(2, all, all, values, svld1_f32(all, w + 2 * stride));
        w += 16;
      }
    }
    if (add) {
      for (unsigned j = 0; j < 16; ++j) {
        svst1_hor_za32(0, j, all, y + j * outputs + b);
        svst1_hor_za32(1, j, all, y + j * outputs + b + 16);
        if (third) svst1_hor_za32(2, j, all, y + j * outputs + b + 32);
      }
    } else {
      const auto bias0 = svld1_f32(all, w), bias1 = svld1_f32(all, w + stride),
                 bias2 = third ? svld1_f32(all, w + 2 * stride) : svdup_f32(0);
      for (unsigned j = 0; j < 16; ++j) {
        svst1_f32(all, y + j * outputs + b,
                  svadd_f32_x(all, svread_hor_za32_f32_m(svdup_f32(0), all, 0, j), bias0));
        svst1_f32(all, y + j * outputs + b + 16,
                  svadd_f32_x(all, svread_hor_za32_f32_m(svdup_f32(0), all, 1, j), bias1));
        if (third)
          svst1_f32(all, y + j * outputs + b + 32,
                    svadd_f32_x(all, svread_hor_za32_f32_m(svdup_f32(0), all, 2, j), bias2));
      }
    }
  }
}
// Each 32 by 32 square covers two output blocks and 32 input rows.
// Accumulate examples in their original order before storing the rows.
__arm_new("za") __arm_locally_streaming
    __attribute__((target("sme"))) static void gradient32(const float* x, const float* dy, std::size_t width,
                                                          std::size_t outputs, std::size_t examples,
                                                          float* rows, std::size_t stride) {
  const auto all = svptrue_b32();
  for (std::size_t i = 0; i + 32 <= width; i += 32) {
    float* at = rows + 16 * i;
    for (unsigned j = 0; j < 16; ++j) {
      svld1_hor_za32(0, j, all, at + j * 16);
      svld1_hor_za32(1, j, all, at + j * 16 + stride);
      svld1_hor_za32(2, j, all, at + j * 16 + 256);
      svld1_hor_za32(3, j, all, at + j * 16 + 256 + stride);
    }
    for (std::size_t e = 0; e < examples; ++e) {
      const auto x0 = svld1_f32(all, x + e * width + i), x1 = svld1_f32(all, x + e * width + i + 16);
      const auto y0 = svld1_f32(all, dy + e * outputs), y1 = svld1_f32(all, dy + e * outputs + 16);
      svmopa_za32_f32_m(0, all, all, x0, y0);
      svmopa_za32_f32_m(1, all, all, x0, y1);
      svmopa_za32_f32_m(2, all, all, x1, y0);
      svmopa_za32_f32_m(3, all, all, x1, y1);
    }
    for (unsigned j = 0; j < 16; ++j) {
      svst1_hor_za32(0, j, all, at + j * 16);
      svst1_hor_za32(1, j, all, at + j * 16 + stride);
      svst1_hor_za32(2, j, all, at + j * 16 + 256);
      svst1_hor_za32(3, j, all, at + j * 16 + 256 + stride);
    }
  }
}
#endif

/// Four numbers to multiply blocks with, one at a time.
struct Factors {
#if defined(__ARM_NEON)
  explicit Factors(const float* from) : v(vld1q_f32(from)) {}
  /// total + block * the kth number
  template <int k>
  Block addProduct(Block total, Block block) const {
    return {{{vfmaq_laneq_f32(total.low.low.v, block.low.low.v, v, k)},
             {vfmaq_laneq_f32(total.low.high.v, block.low.high.v, v, k)}},
            {{vfmaq_laneq_f32(total.high.low.v, block.high.low.v, v, k)},
             {vfmaq_laneq_f32(total.high.high.v, block.high.high.v, v, k)}}};
  }
  float32x4_t v;
#else
  explicit Factors(const float* from) : v(from) {}
  template <int k>
  Block addProduct(Block total, Block block) const {
    return total.plusProduct(block, Block::all(v[k]));
  }
  const float* v;
#endif
};

template <typename Work>
void forEachLane(const Work& work) {
  work(std::integral_constant<int, 0>());
  work(std::integral_constant<int, 1>());
  work(std::integral_constant<int, 2>());
  work(std::integral_constant<int, 3>());
}

/// One block of outputs for several examples, without the constants. Can add to what is there.
template <std::size_t kExamples, bool kAdds>
void multiplyExamples(const float* weights, const float* in, std::size_t inputs, float* out,
                      std::size_t outputs) {
  std::array<Block, kExamples> totals;
  for (std::size_t e = 0; e < kExamples; ++e)
    totals[e] = kAdds ? Block::load(out + e * outputs) : Block::zero();
  std::size_t i = 0;
  for (; i + 4 <= inputs; i += 4, weights += 4 * kBlock) {
    const auto addRow = [&]<int k>(std::integral_constant<int, k>) {
      const Block row = Block::load(weights + k * kBlock);
      for (std::size_t e = 0; e < kExamples; ++e)
        totals[e] = Factors(in + e * inputs + i).addProduct<k>(totals[e], row);
    };
    forEachLane(addRow);
  }
  for (; i < inputs; ++i, weights += kBlock) {
    const Block row = Block::load(weights);
    for (std::size_t e = 0; e < kExamples; ++e)
      totals[e] = totals[e].plusProduct(row, Block::all(in[e * inputs + i]));
  }
  for (std::size_t e = 0; e < kExamples; ++e) totals[e].store(out + e * outputs);
}

/// Adds up the gradient of the weights between some inputs and a block of outputs.
template <std::size_t kExamples>
void addExamples(const float* in, std::size_t inputs, const float* outputGradients, std::size_t outputs,
                 Range some, float* rows) {
  std::array<Block, kExamples> outputGradient;
  for (std::size_t e = 0; e < kExamples; ++e) outputGradient[e] = Block::load(outputGradients + e * outputs);
  std::size_t i = some.begin;
  for (; i + 4 <= some.end; i += 4) {
    const auto addTo = [&]<int k>(std::integral_constant<int, k>) {
      float* const row = rows + (i + k) * kBlock;
      Block total = Block::load(row);
      for (std::size_t e = 0; e < kExamples; ++e)
        total = Factors(in + e * inputs + i).addProduct<k>(total, outputGradient[e]);
      total.store(row);
    };
    forEachLane(addTo);
  }
  for (; i < some.end; ++i) {
    Block total = Block::load(rows + i * kBlock);
    for (std::size_t e = 0; e < kExamples; ++e)
      total = total.plusProduct(outputGradient[e], Block::all(in[e * inputs + i]));
    total.store(rows + i * kBlock);
  }
}

/// Several blocks of outputs for one example.
template <std::size_t kBlocks>
void multiplyBlocks(const float* weights, const float* in, std::size_t inputs, float* out) {
  const std::size_t stride = (inputs + 1) * kBlock;
  std::array<Block, kBlocks> totals;
  totals.fill(Block::zero());
  for (std::size_t i = 0; i <= inputs; ++i, weights += kBlock) {
    const Block factor = Block::all(i < inputs ? in[i] : 1.0f);
    for (std::size_t b = 0; b < kBlocks; ++b)
      totals[b] = totals[b].plusProduct(Block::load(weights + b * stride), factor);
  }
  for (std::size_t b = 0; b < kBlocks; ++b) totals[b].store(out + b * kBlock);
}

/// Pseudo-random numbers from -1 to 1.
class Noise {
 public:
  explicit Noise(std::uint64_t seed) : state_(seed * 0x9E3779B97F4A7C15 + 1) {}
  float next() {
    state_ ^= state_ << 13;
    state_ ^= state_ >> 7;
    state_ ^= state_ << 17;
    return static_cast<float>(state_ >> 40) * (2.0f / (1 << 24)) - 1.0f;
  }

 private:
  std::uint64_t state_;
};

}  // namespace

SILPACK_MINSIZE DenseLayer::DenseLayer(std::size_t inputs, std::size_t outputs, float initialScale,
                                       std::uint64_t seed)
    : inputs_(inputs),
      outputs_(outputs),
      weights_((inputs + 1) * outputs),
      firstMoments_(weights_.size()),
      secondMoments_(weights_.size()),
      inputBlocks_((inputs + kBlock - 1) / kBlock),
      transposedWeights_(inputBlocks_ * kBlock * outputs) {
  Noise noise(seed);
  for (std::size_t w = 0; w < weights_.size(); ++w) {
    const bool isBias = w / kBlock % (inputs + 1) == inputs;
    weights_[w] = isBias ? 0.0f : noise.next() * initialScale;
  }
  emaWeights_ = weights_;
  publishedWeights_ = weights_;
  for (std::size_t block = 0; block < inputBlocks_; ++block) transposeBlock(block);
}

void DenseLayer::forward(const AlignedVector<float>& weights, const float* in, float* out,
                         std::size_t examples) const {
#if defined(SILPACK_APPLE_SME)
  if (sme::kUseMatrices && examples >= 16 && examples % 16 == 0 && inputs_ >= 32 &&
      (outputs_ % 48 == 0 || outputs_ % 32 == 0)) {
    for (std::size_t e = 0; e < examples; e += 16)
      multiply16(weights.data(), in + e * inputs_, out + e * outputs_, inputs_, outputs_, false);
    return;
  }
#endif
  const std::size_t blockSize = kBlock * (inputs_ + 1);
  const std::size_t inGroups = examples / kTogether * kTogether;
  for (std::size_t block = 0; block < outputs_ / kBlock && inGroups > 0; ++block) {
    const float* const rows = &weights[block * blockSize];
    const Block added = Block::load(rows + inputs_ * kBlock);
    for (std::size_t e = 0; e < inGroups; e += kTogether) {
      multiplyExamples<kTogether, false>(rows, in + e * inputs_, inputs_, out + e * outputs_ + block * kBlock,
                                         outputs_);
    }
    for (std::size_t e = 0; e < inGroups; ++e) {
      float* const to = out + e * outputs_ + block * kBlock;
      (Block::load(to) + added).store(to);
    }
  }
  for (std::size_t e = inGroups; e < examples; ++e)
    forwardOne(weights, in + e * inputs_, out + e * outputs_, {0, blocks()});
}

void DenseLayer::forwardOne(const AlignedVector<float>& weights, const float* in, float* out,
                            Range blocks) const {
  const std::size_t blockSize = kBlock * (inputs_ + 1);
  std::size_t block = blocks.begin;
  for (; block + kTogether <= blocks.end; block += kTogether)
    multiplyBlocks<kTogether>(&weights[block * blockSize], in, inputs_, out + block * kBlock);
  for (; block + 2 <= blocks.end; block += 2)
    multiplyBlocks<2>(&weights[block * blockSize], in, inputs_, out + block * kBlock);
  for (; block < blocks.end; ++block)
    multiplyBlocks<1>(&weights[block * blockSize], in, inputs_, out + block * kBlock);
}

void DenseLayer::accumulateParameterGradients(Range blocks, Range inputs, const float* in,
                                              const float* outputGradients, std::size_t examples,
                                              float* gradient) const {
  const std::size_t width = inputs.end - inputs.begin;
  std::size_t firstUnprocessed = 0;
#if defined(SILPACK_APPLE_SME)
  if (sme::kUseMatrices && examples >= 16 && (blocks.end - blocks.begin) % 2 == 0 && width >= 32) {
    const auto stride = (inputs_ + 1) * kBlock;
    for (std::size_t block = blocks.begin; block < blocks.end; block += 2) {
      float* first = gradient + block * stride + inputs.begin * kBlock;
      gradient32(in, outputGradients + block * kBlock, width, outputs_, examples, first, stride);
    }
    firstUnprocessed = width / 32 * 32;
  }
#endif
  for (std::size_t block = blocks.begin; block < blocks.end; ++block) {
    const float* const outputGradient = outputGradients + block * kBlock;
    float* const rows = gradient + (block * (inputs_ + 1) + inputs.begin) * kBlock;
    // The rows of this many inputs stay in the fastest cache for all examples.
    for (std::size_t first = firstUnprocessed; first < width; first += kInputsAtOnce) {
      const Range some = {first, std::min(first + kInputsAtOnce, width)};
      std::size_t e = 0;
      for (; e + kInGradient <= examples; e += kInGradient)
        addExamples<kInGradient>(in + e * width, width, outputGradient + e * outputs_, outputs_, some, rows);
      for (; e < examples; ++e)
        addExamples<1>(in + e * width, width, outputGradient + e * outputs_, outputs_, some, rows);
    }
    if (inputs.end < inputs_) continue;
    float* const constants = rows + width * kBlock;
    Block total = Block::load(constants);
    for (std::size_t e = 0; e < examples; ++e) total = total + Block::load(outputGradient + e * outputs_);
    total.store(constants);
  }
}

void DenseLayer::accumulateInputGradients(Range inputs, const float* outputGradients, float* inputGradients,
                                          std::size_t examples) const {
  // The transposed weights let us reuse the forward pass for input gradients.
  const std::size_t width = inputs.end - inputs.begin;
#if defined(SILPACK_APPLE_SME)
  if (sme::kUseMatrices && examples >= 16 && examples % 16 == 0 && inputs.begin % kBlock == 0 &&
      (width % 48 == 0 || width % 32 == 0) && width > 0) {
    for (std::size_t e = 0; e < examples; e += 16)
      multiply16(&transposedWeights_[inputs.begin * outputs_], outputGradients + e * outputs_,
                 inputGradients + e * width, outputs_, width, true);
    return;
  }
#endif
  const auto forExamples = [&]<std::size_t kCount>(std::integral_constant<std::size_t, kCount>,
                                                   std::size_t e) {
    const float* const outputGradient = outputGradients + e * outputs_;
    float* const to = inputGradients + e * width;
    const float* weights = &transposedWeights_[inputs.begin * outputs_];
    std::size_t i = 0;
    for (; i + kBlock <= width; i += kBlock, weights += kBlock * outputs_)
      multiplyExamples<kCount, true>(weights, outputGradient, outputs_, to + i, width);
    if (i == width) return;
    std::array<float, kCount * kBlock> rest;
    multiplyExamples<kCount, false>(weights, outputGradient, outputs_, rest.data(), kBlock);
    for (std::size_t k = 0; k < kCount; ++k) {
      for (std::size_t j = i; j < width; ++j) to[k * width + j] += rest[k * kBlock + j - i];
    }
  };
  std::size_t e = 0;
  for (; e + kTogether <= examples; e += kTogether)
    forExamples(std::integral_constant<std::size_t, kTogether>(), e);
  for (; e < examples; ++e) forExamples(std::integral_constant<std::size_t, 1>(), e);
}

void DenseLayer::transposeBlock(std::size_t block) {
  const std::size_t first = block * kBlock;
  const std::size_t count = std::min(kBlock, inputs_ - first);
  float* to = &transposedWeights_[first * outputs_];
  for (std::size_t o = 0; o < outputs_; o += kBlock) {
    const float* const from = &weights_[o * (inputs_ + 1) + first * kBlock];
    for (std::size_t k = 0; k < kBlock; ++k, to += kBlock) {
      for (std::size_t i = 0; i < count; ++i) to[i] = from[i * kBlock + k];
    }
  }
}

SILPACK_MINSIZE AdamWTrainer::Gradients AdamWTrainer::makeGradients(std::span<const DenseLayer> layers) {
  Gradients gradients;
  for (const DenseLayer& layer : layers) gradients.emplace_back(layer.parameterCount());
  return gradients;
}

void AdamWTrainer::step(std::span<DenseLayer> layers, std::span<const Gradients* const> parts,
                        std::size_t examples, float learningRate, WorkerPool& workers, float maxEmaDecay) {
  beta1Power_ *= kBeta1;
  beta2Power_ *= kBeta2;
  updateCount_ += 1.0f;
  // At first, only the most recent weights are any good.
  const Float32x16 emaUpdateRate =
      Float32x16::all(1.0f - std::min(maxEmaDecay, (1.0f + updateCount_) / (10.0f + updateCount_)));
  const Float32x16 scaledLearningRate = Float32x16::all(learningRate / (1.0f - beta1Power_));
  const Float32x16 secondMomentScale = Float32x16::all(1.0f / (1.0f - beta2Power_));
  const Float32x16 share = Float32x16::all(1.0f / static_cast<float>(examples));
  const Float32x16 decayFactor = Float32x16::all(1.0f - learningRate * kWeightDecay);

  struct Chunk {
    std::size_t layer;
    std::size_t begin;
  };
  Array<Chunk> chunks;
  for (std::size_t i = 0; i < layers.size(); ++i) {
    for (std::size_t at = 0; at < layers[i].weights_.size(); at += kChunk) chunks.push_back({i, at});
  }
  workers.run(chunks.size(), [&](std::size_t c) {
    const auto [index, begin] = chunks[c];
    DenseLayer& layer = layers[index];
    const std::size_t end = std::min(begin + kChunk, layer.weights_.size());
    for (std::size_t w = begin; w < end; w += kBlock) {
      Float32x16 gradient = Float32x16::zero();
      for (const Gradients* part : parts) gradient = gradient + Float32x16::load(&(*part)[index][w]);
      gradient = gradient * share;
      const Float32x16 firstMoment = (Float32x16::load(&layer.firstMoments_[w]) * Float32x16::all(kBeta1))
                                         .plusProduct(gradient, Float32x16::all(1.0f - kBeta1));
      const Float32x16 secondMoment = (Float32x16::load(&layer.secondMoments_[w]) * Float32x16::all(kBeta2))
                                          .plusProduct(gradient * gradient, Float32x16::all(1.0f - kBeta2));
      firstMoment.store(&layer.firstMoments_[w]);
      secondMoment.store(&layer.secondMoments_[w]);
      const Float32x16 denominator = (secondMoment * secondMomentScale).squareRoot() + Float32x16::all(1e-8f);
      const Float32x16 weight =
          Float32x16::load(&layer.weights_[w]) * decayFactor - scaledLearningRate * firstMoment / denominator;
      weight.store(&layer.weights_[w]);
      const Float32x16 emaWeight = Float32x16::load(&layer.emaWeights_[w]);
      emaWeight.plusProduct(weight - emaWeight, emaUpdateRate).store(&layer.emaWeights_[w]);
    }
  });

  constexpr std::size_t kBlocksAtOnce = 8;
  chunks.clear();
  for (std::size_t i = 0; i < layers.size(); ++i) {
    for (std::size_t at = 0; at < layers[i].inputBlocks_; at += kBlocksAtOnce) chunks.push_back({i, at});
  }
  workers.run(chunks.size(), [&](std::size_t c) {
    DenseLayer& layer = layers[chunks[c].layer];
    const std::size_t end = std::min(chunks[c].begin + kBlocksAtOnce, layer.inputBlocks_);
    for (std::size_t block = chunks[c].begin; block < end; ++block) layer.transposeBlock(block);
  });
}

}  // namespace silpack
