#pragma once

#include <cstdint>
#include <span>

#include "core/symbols/field_model.h"
#include "core/symbols/symbol_coder.h"

namespace silpack {

// Forecasts symbols in its own way, for FieldModels to take into account.
class SymbolForecaster {
 public:
  virtual ~SymbolForecaster() = default;

  /// The probability of each value of the next symbol, or nothing. Asked for every symbol, just
  /// before it is coded.
  virtual std::span<const float> forecast(const FieldModel& model) = 0;
  /// Optionally adjust the final probabilities. Keep the model learning the actual bits.
  virtual std::uint32_t code(SymbolCoder& coder, FieldModel& model, std::uint32_t value) {
    return coder.codeWith(model, value);
  }
  /// Takes in the symbol.
  virtual void learn(const FieldModel& model, std::uint32_t value) = 0;
};

// Codes symbols with FieldModels, in either direction, like SymbolCoder. Without a
// SymbolCoder, it codes nothing and only returns what it is given. That is for a dry run of the
// compressor, to learn about what lies ahead.
class FieldCoder {
 public:
  explicit FieldCoder(SymbolCoder* coder) : coder_(coder) {}

  bool isDryRun() const { return !coder_; }
  /// Asks this one for forecasts from now on. Null for no one.
  void setForecaster(SymbolForecaster* forecaster) { forecaster_ = forecaster; }

  std::uint32_t code(FieldModel& model, std::uint32_t value, const FieldModel::Situation& situation) {
    if (!coder_) return value;
    model.begin(situation, forecaster_ ? forecaster_->forecast(model) : std::span<const float>());
    const std::uint32_t result =
        forecaster_ ? forecaster_->code(*coder_, model, value) : coder_->codeWith(model, value);
    if (forecaster_) forecaster_->learn(model, result);
    return result;
  }

  /// The same for any other model of the kind that SymbolCoder takes.
  template <typename Model>
  std::uint32_t codeWith(Model& model, std::uint32_t value) {
    return coder_ ? coder_->codeWith(model, value) : value;
  }

 private:
  SymbolCoder* coder_;
  SymbolForecaster* forecaster_ = nullptr;
};

}  // namespace silpack
