#pragma once

#include <cstdint>
#include <map>
#include <memory>
#include <span>
#include <unordered_set>
#include <vector>

#include "core/progress.h"
#include "core/symbols/field_coder.h"
#include "core/symbols/symbol_coder.h"
#include "files/ooffice/call_coder.h"
#include "files/ooffice/code_forecaster.h"
#include "files/ooffice/code_listing.h"
#include "files/ooffice/x86_instruction_state.h"
#include "files/ooffice/forward_branches.h"
#include "files/ooffice/jump_coder.h"
#include "files/ooffice/opcode_coder.h"
#include "files/ooffice/operand_coder.h"
#include "files/ooffice/pe_image.h"
#include "files/ooffice/stack_analysis.h"
#include "files/ooffice/jump_table_coder.h"

namespace silpack::ooffice {

// Codes machine code, instruction by instruction and field by field. The same functions do it
// in both directions: they read every field from the image, code it, and write back the result. The
// compressor finds everything in the image already. For the decompressor it fills up on the way.
class X86InstructionCoder {
 public:
  // What the compressor finds out beforehand.
  struct Facts {
    const CodeListing& listing;
    const StackAnalysis& stack;
  };

  /// With a FieldCoder for that, this is a dry run, to make a listing. `facts` is null in the dry run
  /// and for the decompressor.
  /// `outline` is what is known of the image outside the code, see DataCoder.
  X86InstructionCoder(FieldCoder& coder, const PeImage& layout, std::span<std::uint8_t> image,
                      ByteView outline, const Facts* facts);

  void codeSection(const PeImage::Section& section, progress::Stream* progress = nullptr);

  const CodeListing& listing() const { return listing_; }
  const FunctionTable& functions() const { return state_.functions; }
  /// All addresses outside the code that it mentions.
  const std::unordered_set<std::uint32_t>& mentioned() const { return operands_.addressBook().mentioned(); }
  /// Where the code holds absolute addresses, in order.
  const std::vector<std::uint32_t>& addresses() const { return addresses_; }

 private:
  // A table that an instruction refers to.
  struct Table {
    bool hasBytes = false;
    std::uint32_t expectedSize = 0;
    std::uint32_t defaultCase = 0;
    // For a table whose place is not known yet:
    std::uint32_t reference = 0;  // where to put the address
    std::uint32_t address = 0;    // only the compressor knows it
  };

  void codeInstruction();
  void codeOpcode();
  void codeDisplacement();
  void codeImmediate();
  void codeTarget();
  // Preserve the range above the image for instruction indexes. On unusually
  // large images, fall back to encoding all distances in bytes.
  bool countsInstructions() const { return !coder_.isDryRun() && image_.size() < JumpLabels::kForward; }
  // The displacement of each forward branch is filled in when the target is reached.
  void resolveBranches();
  /// Whether there is padding up to the next multiple of 16 where a function has ended.
  bool codeGap();
  /// The same where an instruction starts with `byte`, which is a typical one for padding.
  bool codePadding(std::uint8_t byte);
  bool isPadding(std::uint8_t byte) const;
  void skipPadding(std::uint8_t byte);
  std::uint32_t paddingEnd() const;
  void codeByte();
  void codeTable(const Table& table);
  /// Codes whether one of the tables that were waited for is here.
  void findTable();

  void startFunction();
  void referToFunction(FunctionTable::Id id, FunctionTable::Reference reference);
  void fillIn(FunctionTable::Reference reference, std::uint32_t address);
  /// Bytes of arguments removed by the current instruction, if it is a call.
  int codePopped();
  /// Whether the instruction refers to a table that follows the function.
  bool codeIsTable(std::uint32_t address);
  bool codeIsFunction(std::uint32_t address);
  void noteTables();
  void list(CodeListing::Item::Kind kind);

  std::uint32_t measureTable() const;
  CallCoder::Target targetAt(std::uint32_t address, CallCoder::Manner manner) const;
  std::int32_t read(int offset, int size) const {
    return x86::readSigned(image_, position_ + static_cast<std::uint32_t>(offset), size);
  }
  void write(int offset, int size, std::int32_t value);

  const PeImage& layout_;
  std::span<std::uint8_t> image_;
  const Facts* facts_;

  FieldCoder& coder_;
  X86InstructionState state_;
  std::unique_ptr<CodeForecaster> forecaster_;  // none for a dry run
  OpcodeCoder opcodes_{coder_, state_};
  OperandCoder operands_;
  JumpCoder jumps_{coder_, state_};
  CallCoder calls_{coder_, state_};
  JumpTableCoder tableCoder_{coder_, state_};
  FieldModel gap_;
  FieldModel isPadding_;
  FieldModel isTailCall_;
  FieldModel isTable_;
  FieldModel isFunction_;
  FieldModel whichTable_;
  FieldModel byte_;
  FieldModel literal_{{.name = "unaligned branch", .sets = {1}}};
  ForwardBranches forwardBranches_;

  PeImage::Section section_;
  std::uint32_t position_ = 0;
  bool startsFunction_ = false;
  bool isWaitingForTable_ = false;         // whether the current instruction refers to one
  std::map<std::uint32_t, Table> tables_;  // ahead
  std::vector<Table> tablesSomewhere_;     // ahead, but it is not known where
  int lastCompared_ = -1;
  std::uint32_t lastCondition_ = 0;  // where the last conditional jump went

  CodeListing listing_;
  std::vector<std::uint32_t> addresses_;
};

}  // namespace silpack::ooffice
