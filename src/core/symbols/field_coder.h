#pragma once

#include <cstdint>

#include "core/symbols/field_model.h"
#include "core/symbols/symbol_coder.h"

namespace silpack {

// Codes symbols with FieldModels, in either direction, like SymbolCoder. Without a
// SymbolCoder, it codes nothing and only returns what it is given. That is for a dry run of the
// compressor, to learn about what lies ahead.
class FieldCoder {
 public:
  explicit FieldCoder(SymbolCoder* coder) : coder_(coder) {}

  bool isDryRun() const { return !coder_; }

  std::uint32_t code(FieldModel& model, std::uint32_t value, const FieldModel::Situation& situation) {
    if (!coder_) return value;
    model.begin(situation);
    return coder_->codeWith(model, value);
  }

  /// The same for any other model of the kind that SymbolCoder takes.
  template <typename Model>
  std::uint32_t codeWith(Model& model, std::uint32_t value) {
    return coder_ ? coder_->codeWith(model, value) : value;
  }

 private:
  SymbolCoder* coder_;
};

}  // namespace silpack
