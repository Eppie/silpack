#pragma once

#include <cstddef>
#include <span>
#include <vector>

#include "files/mr/slice.h"

namespace silpack::mr {

// Predicts a pixel as a weighted sum of its nearest neighbors. The weights are those that would
// have worked best for the pixels around it, and for the same part of the slices before.
//
// What it takes to find the weights is a table of the average product of each pair of neighbors.
// The tables of all pixels before this one are added up, fading with the distance.
class LocalLeastSquares {
 public:
  struct Options {
    std::size_t neighbors = 30;
    float fade = 0.9f;         // per pixel of distance
    float shareOfPast = 0.3f;  // how much the slices before count. 0 to ignore them
  };

  LocalLeastSquares(const Options& options, std::size_t width, std::size_t height);

  void beginSlice();
  void beginRow(std::size_t y);

  /// Predicts the pixel at `at`, in column `x`, from those before it.
  float predict(const float* at, std::size_t x);

  /// Learns the pixel that was predicted last.
  void learn(std::size_t x, float value, float importance);

  /// Instead of predict() and learn(), where nothing can be learned.
  void skip(std::size_t x);

 private:
  // The table is symmetric, so only one half is stored, column by column. The last row is for the
  // products with the pixel itself. Each column begins at a multiple of 4 rows.
  using Table = std::vector<float>;
  float* column(float* table, std::size_t j) const { return table + starts_[j]; }

  void gather(const float* at);
  void addProducts(float* table, float importance, float keep) const;
  void blurPast();
  void solve();

  std::size_t neighbors_;
  std::size_t rows_;  // neighbors and the pixel itself, rounded up
  float fade_;
  float shareOfPast_;
  std::size_t width_;
  std::vector<std::ptrdiff_t> offsets_;
  std::vector<std::ptrdiff_t> starts_;
  std::size_t tableSize_ = 0;

  Table above_;                // one table per column, of the pixels above
  Table nearby_;               // the same, added up over the row
  Table left_;                 // of the pixels to the left
  Table factor_;               // scratch
  std::vector<float> values_;  // of the neighbors, relative to base_, and of the pixel
  std::vector<float> weights_;
  float base_ = 0.0f;

  // One table for each block of pixels: of the slices before, and of this slice.
  std::size_t blocksAcross_;
  std::size_t blocksDown_;
  std::size_t blockRow_ = 0;
  Table past_;
  Table present_;
};

}  // namespace silpack::mr
