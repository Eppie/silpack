#pragma once

#include <cstdint>
#include <map>
#include <span>
#include <vector>

#include "core/symbols/field_coder.h"
#include "core/symbols/symbol_coder.h"
#include "files/ooffice/call_coder.h"
#include "files/ooffice/code_listing.h"
#include "files/ooffice/code_state.h"
#include "files/ooffice/jump_coder.h"
#include "files/ooffice/opcode_coder.h"
#include "files/ooffice/operand_coder.h"
#include "files/ooffice/pe_image.h"
#include "files/ooffice/stack_analysis.h"
#include "files/ooffice/table_coder.h"

namespace silpack::ooffice {

// Codes machine code, instruction by instruction and field by field. The same functions do it
// in both directions: they read every field from the image, code it, and write back the result. The
// compressor finds everything in the image already. For the decompressor it fills up on the way.
class CodeCoder {
 public:
  // What the compressor finds out beforehand.
  struct Facts {
    const CodeListing& listing;
    const StackAnalysis& stack;
  };

  /// Without `symbols` this is a dry run, to make a listing. `facts` is null in the dry run
  /// and for the decompressor.
  CodeCoder(SymbolCoder* symbols, const PeImage& layout, std::span<std::uint8_t> image, const Facts* facts);

  void codeSection(const PeImage::Section& section);

  const CodeListing& listing() const { return listing_; }
  /// Where the code holds absolute addresses, in order.
  const std::vector<std::uint32_t>& addresses() const { return addresses_; }

 private:
  // A table that an instruction refers to.
  struct Table {
    bool hasBytes = false;
    std::uint32_t expectedSize = 0;
  };

  void codeInstruction();
  void codeOpcode();
  void codeDisplacement();
  void codeImmediate();
  void codeTarget();
  /// Whether it is padding up to the next multiple of 16.
  bool codePadding(std::uint8_t byte);
  void codeByte();
  void codeTable(const Table& table);

  void startFunction();
  void referToFunction(FunctionTable::Id id, FunctionTable::Reference reference);
  void fillIn(FunctionTable::Reference reference, std::uint32_t address);
  /// Bytes of arguments removed by the current instruction, if it is a call.
  int codePopped();
  void noteTables();
  void list(CodeListing::Item::Kind kind);

  std::uint32_t measureTable() const;
  CallCoder::Target targetAt(std::uint32_t address) const;
  std::int32_t read(int offset, int size) const {
    return x86::readSigned(image_, position_ + static_cast<std::uint32_t>(offset), size);
  }
  void write(int offset, int size, std::int32_t value);

  const PeImage& layout_;
  std::span<std::uint8_t> image_;
  const Facts* facts_;

  FieldCoder coder_;
  CodeState state_;
  OpcodeCoder opcodes_{coder_, state_};
  OperandCoder operands_{coder_, state_};
  JumpCoder jumps_{coder_, state_};
  CallCoder calls_{coder_, state_};
  TableCoder tableCoder_{coder_};
  FieldModel isPadding_;
  FieldModel isTailCall_;
  FieldModel byte_;

  PeImage::Section section_;
  std::uint32_t position_ = 0;
  bool startsFunction_ = false;
  std::map<std::uint32_t, Table> tables_;  // ahead
  int lastCompared_ = -1;

  CodeListing listing_;
  std::vector<std::uint32_t> addresses_;
};

}  // namespace silpack::ooffice
