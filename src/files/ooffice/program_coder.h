#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

#include "core/array.h"
#include "core/progress.h"
#include "core/symbols/field_coder.h"
#include "core/symbols/number_model.h"
#include "core/symbols/symbol_coder.h"
#include "files/ooffice/data_coder.h"
#include "files/ooffice/pe_image.h"
#include "files/ooffice/x86_instruction_coder.h"

namespace silpack::ooffice {

// Codes a whole program, in either direction. For the decompressor, the image starts out empty.
class ProgramCoder {
 public:
  ProgramCoder(SymbolCoder& coder, std::span<std::uint8_t> image) : coder_(coder), image_(image) {}

  void encode(const PeImage& layout) { code(&layout); }
  void decode() { code(nullptr); }

 private:
  using Places = Array<std::uint32_t>;

  void code(const PeImage* parsed);
  /// Codes the code, and then the pointers to it. Adds the places of addresses in the code.
  void codeInstructions(FieldCoder& fields, const PeImage& layout, DataCoder& data, Places& places,
                        bool isEncoding, progress::Stream& progress);
  /// Corrects places of addresses that were `found`, given the `real` ones.
  Places codeExceptions(const Places& found, const Places& real, std::size_t tableSize);
  void codePlaces(Places& places, std::size_t maxCount);

  SymbolCoder& coder_;
  std::span<std::uint8_t> image_;
  NumberModel numbers_{12};
};

}  // namespace silpack::ooffice
