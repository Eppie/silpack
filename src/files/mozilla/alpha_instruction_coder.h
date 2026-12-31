#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <optional>
#include <span>
#include <unordered_map>
#include <vector>

#include "core/hash.h"
#include "core/model/gru_predictor.h"
#include "core/progress.h"
#include "core/symbols/context_mixing_symbol_model.h"
#include "core/symbols/symbol_coder.h"
#include "core/symbols/value_history.h"
#include "files/mozilla/branches.h"
#include "files/mozilla/field_compatibility_model.h"
#include "files/mozilla/field_scores.h"
#include "files/mozilla/got_reference_model.h"
#include "files/mozilla/instruction_guide.h"
#include "files/mozilla/register_forecast.h"

namespace silpack::mozilla {

// A symbol for a procedure.
struct CodeFunction {
  std::uint64_t methodNameHash = 0;  // a hash of the name without the class
  std::uint64_t classNameHash = 0;   // the same for the class
  std::uint64_t address = 0;
  std::uint64_t parameterTypesHash = 0;  // hash of the parameter types
  std::uint64_t methodPrefixHash = 0;    // first few letters, e.g. Get or Set
  std::uint64_t arity = 0;      // estimated number of arguments
  bool isPlaced = false;        // whether the code told where it is
};

// The machine code of one library, and what is known about its surroundings.
struct CodeSection {
  static constexpr std::uint64_t kAlignment = 16;  // of procedures

  std::uint64_t address = 0;
  std::uint64_t globalPointer = 0;
  std::uint64_t gotAddress = 0;
  std::vector<GotEntry> gotEntries;
  // The addresses in the following come out together with the code.
  std::vector<CodeFunction> functions;
  std::vector<std::uint64_t> procedures;  // where they start, in order
  std::vector<std::uint32_t> words;
};

// Codes Alpha machine code, in either direction. Every instruction is a word of 4 bytes, and
// is coded as a series of units: the operation, then its registers, then its constant.
class AlphaInstructionCoder {
 public:
  explicit AlphaInstructionCoder(SymbolCoder& coder);

  /// The words come out in place; everything else must be there before.
  void code(CodeSection& section, progress::Stream& progress);

 private:
  static constexpr std::size_t kMaxUnits = 10;
  static constexpr std::size_t kRegisters = 32;
  static constexpr std::size_t kMatches = 4;

  // The kinds of units. Each has a model.
  enum Unit : std::size_t {
    kOpcodeToken,
    kFunction,
    kFirstRegister,
    kSecondRegister,
    kOperand,
    kResult,
    kHighByte,
    kLowByte,
    kGotEntryHigh,
    kGotEntryLow,
    kBranchHigh,
    kBranchMiddle,
    kBranchLow,
    kRare,
    kForward,
    kCallee,
    kEntry,
    kExpected,
    kFirstOutside,
    kLabel = kFirstOutside,
    kResolved,
    kStart,
    kFunctionChoice,
    kCalledHere,
    kUnits
  };

  // An instruction that has been coded.
  struct Past {
    std::array<std::uint8_t, kMaxUnits> units{};
    std::size_t count = 0;
    std::uint8_t opcodeToken = 0;
    std::uint8_t isLabel = 0;     // whether an earlier branch leads here
    std::uint8_t resolved = 0;    // the first of these branches
    std::uint64_t operationHash = 0;  // hash of what it does, without its registers and constants
    std::uint64_t registers = 0;
    std::uint64_t skeleton = 0;  // omits registers and addresses
    std::uint64_t all = 0;       // hash of everything
    std::size_t callee = 0;      // the number of the procedure that it calls, or 0
  };

  // The last place where the latest instructions occurred before.
  struct Match {
    std::size_t minLength = 0;
    bool ignoresRegisters = false;
    std::vector<std::uint32_t> lastSeen;
    std::size_t position = 0;  // 0 for none
    std::size_t length = 0;
    std::size_t misses = 0;
  };

  // The contexts of the next unit.
  class Contexts {
   public:
    /// Everything added from here on is combined with `seed`.
    void start(std::initializer_list<std::uint64_t> seed) {
      seed_ = hashOf(seed);
      count_ = 0;
    }
    void add(std::initializer_list<std::uint64_t> parts) {
      values_[count_++] = hashOf({seed_, hashOf(parts)});
    }
    std::span<const std::optional<std::uint64_t>> values() const { return std::span(values_).first(count_); }

   private:
    std::array<std::optional<std::uint64_t>, 48> values_;
    std::size_t count_ = 0;
    std::uint64_t seed_ = 0;
  };

  void codeStart();
  void codeProcedureSymbols();
  std::size_t codeOtherFunction(std::size_t number, bool wasSkipped);
  void beginProcedure();
  std::uint32_t codeWord(std::uint32_t word);
  void codeLabels();
  std::uint32_t codeOpcodeToken(std::uint32_t operation);
  std::uint32_t codeFunction(std::uint32_t word, std::uint32_t operation);
  /// `kind` says what the instruction does, and `before` which registers have been coded already.
  std::uint32_t codeRegister(Unit unit, std::uint32_t value, std::uint64_t kind, std::uint64_t before);
  std::uint32_t codeOperand(std::uint32_t value, std::uint64_t kind, std::uint32_t a);
  std::uint32_t codeBranch(std::uint32_t distance, std::uint32_t operation, std::uint32_t a);
  /// Returns nothing if the call has to be coded like any other branch.
  std::optional<std::uint32_t> codeCall(std::uint32_t distance);
  void codeCalledHere();
  bool codeExpected(bool isExpected, std::uint64_t about);
  std::uint32_t codeJumpHint(std::uint32_t value, std::uint32_t function, std::uint32_t b);
  std::uint32_t codeConstant(std::uint32_t value, std::uint32_t operation, std::uint32_t a, std::uint32_t b);
  std::uint32_t codePointerPart(std::uint32_t value, std::uint32_t operation, std::uint32_t b);
  std::uint32_t codeGotReference(std::uint32_t value, std::uint32_t a);
  void initializeModel(Unit unit, std::size_t hintCount, std::size_t forecastCount, bool useFieldNetwork);
  /// Codes a unit in the contexts that contexts_ has.
  std::uint32_t codeUnit(Unit unit, std::uint32_t value);
  std::uint32_t codeUnit(Unit unit, std::uint32_t value, std::span<const Hint> hints);
  std::array<Hint, kMatches> matchHints(Unit unit) const;
  std::optional<Hint> hintFrom(const Match& match, Unit unit) const;

  void finishWord(std::uint32_t word);
  void updateValues(std::uint32_t word);
  void updateMatch(Match& match);

  std::size_t index() const { return (address_ - section_->address) / 4; }
  const Past& past(std::size_t age) const { return history_[history_.size() - age]; }

  SymbolCoder& coder_;
  std::array<std::optional<ContextMixingSymbolModel>, kUnits> models_;
  Contexts contexts_;
  std::array<ValueHistory, kUnits> valueMemory_;
  std::span<const float> forecastFromHistory(Unit unit, std::span<const float> base);

  void addRoleContexts();
  std::array<std::size_t, 5> unitMixerContextIds(std::span<const Hint> hints) const;
  std::array<std::uint64_t, 34> fieldClues() const;

  // Each step of the network predicts an instruction field. It sees the earlier fields
  // and facts about the registers, branches and the instructions that came before.
  std::span<const float> forecast(Unit unit);
  static constexpr std::uint32_t kValues = 256;
  static constexpr std::uint32_t kFactValues = 2048;
  static constexpr std::uint32_t kTokens = kUnits * (kValues + 1) + 24 * kFactValues;
  GruPredictor network_{{.tokenCount = kTokens,
                         .hiddenSize = 64,
                         .bpttWindow = 64,
                         .recurrentLearningRate = 0.002f,
                         .outputLearningRate = 0.018f}};
  std::array<std::size_t, kUnits> outputs_{};
  std::vector<std::uint32_t> tokens_;

  // This network sees entire instructions, so the same number of steps covers
  // several times as much code.
  GruPredictor operationNetwork_{{.tokenCount = 49152,
                                  .hiddenSize = 128,
                                  .bpttWindow = 48,
                                  .recurrentLearningRate = 0.002f,
                                  .outputLearningRate = 0.011f}};
  std::size_t operationOutput_ = operationNetwork_.addOutputHead(64);
  std::array<std::uint64_t, 56> operationClues() const;
  std::span<const float> forecastOpcodeToken();
  std::span<const float> forecastRegister(Unit unit);
  RegisterForecast registers_;
  struct Offset {
    std::uint64_t base = 0;
    std::uint32_t offset = 0, clock = 0, op = 0, reg = 0;
  };
  std::array<Offset, kRegisters> recentOffsets_{};
  std::array<std::uint32_t, kRegisters> lastOffsetForRegister_{};
  std::array<std::uint32_t, kRegisters> previousDelta_{};
  std::array<Offset, 1024> offsets_{};
  // Stack slots have a lifetime within one procedure. Keep them separate
  // from object accesses at the same displacement.
  struct Slot {
    Offset access;
    std::uint32_t count = 0, store = 0, load = 0, address = 0;
  };
  std::array<Slot, 256> stackSlots_{};
  std::uint32_t nextSlot_ = 0;
  FieldScores<64, 68> offsetScores_;
  FieldCompatibilityModel<64, true> offsetMatch_;
  std::span<const float> forecastOffset();
  void learnOffset(std::uint32_t value);

  GotReferenceModel gotReferences_;
  InstructionGuide guide_{kUnits};
  CodeSection* section_ = nullptr;
  std::uint64_t address_ = 0;  // of the current instruction

  std::vector<Past> history_;
  Past current_;
  std::array<Match, kMatches> matches_;
  static constexpr std::size_t kLongest = 7;
  std::array<std::uint64_t, kLongest> operations_{};  // hashes of the last 0, 1, 2... of them
  std::array<std::uint64_t, kLongest> all_{};         // the same for everything about them

  std::uint64_t afterCall_ = 0;    // the address behind the latest call
  std::uint64_t pointerBase_ = 0;  // what the latest half of the global pointer was relative to

  std::size_t nextProcedure_ = 0;
  std::size_t nextFunction_ = 0;  // the symbol that is likely to come next
  std::size_t lastFunction_ = 0;
  std::uint64_t functionChoices_ = 0;
  std::uint32_t lastRank_ = 0;
  std::size_t previousLength_ = 0;  // of the last procedure, in instructions
  CodeFunction procedure_;          // The symbol for the current procedure, if known.

  CallTargets calls_;
  std::uint64_t recentRanks_ = 0;
  std::uint64_t recentEntries_ = 0;
  std::uint64_t calledHere_ = 0;
  bool isCalled_ = false;         // whether there were calls to the current procedure before it
  std::size_t libraryStart_ = 0;  // where the current library starts in history_

  std::vector<std::size_t> pending_;  // branches to places that have not come up yet

  std::array<std::uint64_t, kRegisters> values_{};        // hash of how the contents came about
  std::array<std::uint32_t, kRegisters> lastConstant_{};  // the last one used with the register
  std::unordered_map<std::uint32_t, std::uint64_t> stack_;
  bool calleeIsKnown_ = false;  // whether the procedure register comes from a global slot
  std::uint32_t frameSize_ = 0;
  std::size_t sinceStart_ = 0;  // instructions since the start of the procedure
  std::size_t sinceCall_ = 0;
  std::uint32_t arguments_ = 0;  // which argument registers have been set since the last call
  bool ended_ = true;            // whether the code cannot continue here
  std::array<std::uint32_t, 2> unread_ = {31, 31};
  std::array<std::uint32_t, kRegisters> savedAt_{};
  std::uint32_t lastWritten_ = 31;
  std::uint32_t writtenBefore_ = 31;
};

}  // namespace silpack::mozilla
