#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <unordered_map>
#include <vector>

#include "core/model/gru_predictor.h"
#include "core/symbols/field_coder.h"
#include "files/ooffice/x86_instruction_state.h"
#include "files/ooffice/instruction_match_model.h"

namespace silpack::ooffice {

// Forecasts the fields of instructions with a neural network that reads the code as one long
// sequence of fields. It also gets to know what the X86InstructionState says.
class CodeForecaster final : public SymbolForecaster {
 public:
  explicit CodeForecaster(const X86InstructionState& state);

  std::span<const float> forecast(const FieldModel& model) override;
  void beginInstruction() { match_.start(); }
  std::uint32_t code(SymbolCoder& coder, FieldModel& model, std::uint32_t value) override {
    return match_.code(coder, model, value, field(model).number);
  }
  void learn(const FieldModel& model, std::uint32_t value) override;

 private:
  static constexpr std::size_t kMostFields = 64;
  static constexpr std::size_t kValues = 256;
  static constexpr std::size_t kMostFacts = 32;
  static constexpr std::size_t kFactValues = 4096;
  static constexpr std::size_t kTokens = kMostFields * (kValues + 1) + kMostFacts * kFactValues;

  struct Field {
    std::size_t number = 0;
    std::size_t output = 0;
  };
  Field& field(const FieldModel& model);
  void addFacts();

  const X86InstructionState& state_;
  InstructionMatchModel match_;
  GruPredictor network_{{.tokenCount = kTokens,
                         .hiddenSize = 128,
                         .bpttWindow = 64,
                         .recurrentLearningRate = 0.0025f,
                         .outputLearningRate = 0.027f}};
  std::unordered_map<const FieldModel*, Field> fields_;
  std::vector<std::uint32_t> tokens_;  // that the network has not seen yet
};

}  // namespace silpack::ooffice
