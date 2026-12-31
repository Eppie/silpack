#pragma once

#include <array>
#include <cstddef>
#include <span>
#include <vector>

#include "core/model/dense_layer.h"
#include "core/parallel.h"
#include "files/mr/scanner.h"

namespace silpack::mr {

// Predicts the pixels of dark areas, where there is nothing but noise. The scanner computes its
// images from waves, so even noise is not entirely random.
//
// This is a neural network that learns all it knows before the first pixel, from simulated scans.
// For each pixel it works out a list of numbers, the state, and improves it in a few steps. Each step
// looks at the states of the pixel itself and of its nearest neighbors as the step before left them.
class NoiseNetwork {
 public:
  /// The number of values that it tells apart. The last one stands for all higher ones too.
  static constexpr std::size_t kValues = 48;
  using Probabilities = std::array<float, kValues>;

  /// Practices for a scan with this many slices, of `width` pixels wide. With `lessons` around
  /// 15,000, this takes a minute or two.
  NoiseNetwork(const Placement& placement, std::size_t width, std::size_t slices, std::size_t lessons);

  /// Looks at the pixels before the one at `at`. To be called for all pixels of a slice, in order.
  void visit(const float* at, std::size_t y, std::size_t x, const Origin& origin);
  /// How likely each value is for the pixel of the last visit. This takes a while the first time.
  const Probabilities& expect();

 private:
  // The states of all pixels in a part of an image, with a border of zeros.
  class Grid {
   public:
    Grid(std::size_t width, std::size_t height);
    float* at(std::size_t y, std::size_t x);
    const float* at(std::size_t y, std::size_t x) const;
    /// Puts the states of the neighbors of a pixel one after another.
    void gather(std::size_t y, std::size_t x, float* to) const;
    /// The states of one neighbor of each pixel in a row, from the first pixel on.
    void copyRow(std::size_t y, std::size_t neighbor, std::span<float> to) const;

   private:
    std::size_t stride_;
    std::vector<float> values_;
  };
  struct Tile;

  void practice(const Placement& placement, std::size_t slices, std::size_t lessons);
  /// Works out how the weights should change to predict the pixels of these tiles better.
  void study(std::span<Tile> tiles, std::span<const std::ptrdiff_t> offsets,
             AdamWTrainer::Gradients& gradients, WorkerPool& workers) const;
  // What it consists of, for a part of a tile that begins at pixel `first`.
  void takeStep(Tile& tile, std::size_t step, std::size_t first) const;
  void compare(Tile& tile, std::size_t first) const;
  void goBack(Tile& tile, std::size_t step, std::size_t first) const;
  /// What all tiles say about the weights between one neighbor and some blocks of outputs.
  void findGradient(std::span<const Tile> tiles, std::size_t layer, std::size_t neighbor, Range blocks,
                    float* gradient) const;

  // The first one looks at pixels, then there is one for each step. The last two turn a state into
  // chances.
  std::vector<DenseLayer> layers_;
  std::vector<std::ptrdiff_t> offsets_;  // of the pixels to look at
  // Each step looks at most one row up. Keep the inputs and partial
  // results for as many rows as the network can still reach.
  const float* state(std::size_t y, std::size_t x, std::size_t step);
  std::size_t width_;
  std::vector<Grid> states_;
  std::vector<float> pixels_;
  std::vector<std::size_t> ready_;
  std::size_t x_ = 0;
  std::size_t y_ = 0;
  Probabilities probabilities_{};
  bool isExpected_ = false;  // whether these are for the last visit
};

}  // namespace silpack::mr
