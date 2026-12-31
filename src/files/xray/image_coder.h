#pragma once

#include <cstddef>
#include <vector>

#include "core/parallel.h"
#include "core/symbols/symbol_coder.h"
#include "files/xray/calibration.h"
#include "files/xray/pixel_history.h"
#include "files/xray/interference.h"
#include "files/xray/pixel_coder.h"
#include "files/xray/residual_scale_model.h"
#include "files/xray/stage.h"

namespace silpack::xray {

// Codes the pixels of an X-ray, row by row.
class ImageCoder {
 public:
  ImageCoder(SymbolCoder& coder, std::size_t width);
  ImageCoder(const ImageCoder&) = delete;
  ImageCoder& operator=(const ImageCoder&) = delete;

  /// Codes the next pixel, which must be below 2^PixelCoder::kPixelBits.
  int code(int pixel);

 private:
  Interference interference_;
  PixelHistory image_;  // without that
  ResidualScaleModel firstSpread_;
  std::vector<Stage> stages_;
  std::vector<Regression*> regressions_;  // of all stages, those with the most terms first
  WorkerPool workers_;
  std::vector<float> predictions_;  // of all experts in the stages so far
  Calibration calibration_;
  PixelCoder pixels_;
};

}  // namespace silpack::xray
