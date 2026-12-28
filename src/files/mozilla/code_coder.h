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
#include "core/model/sequence_network.h"
#include "core/symbols/blended_symbol_model.h"
#include "core/symbols/symbol_coder.h"
#include "files/mozilla/field_match.h"
#include "files/mozilla/field_scores.h"
#include "files/mozilla/register_forecast.h"

namespace silpack::mozilla {

// What a slot of the global offset table stands for. Code reaches everything outside its own
// library through these.
struct GlobalSlot {
  /// The same for the same name in all libraries. Slots without a name have numbers from
  /// kUnnamed up, in order.
  std::uint32_t identity = 0;
  std::uint64_t value = 0;
  std::uint64_t owner = 0;  // a hash of the class that the name belongs to
  static constexpr std::uint32_t kUnnamed = 0xF000;
};

// A symbol for a procedure.
struct CodeFunction {
  std::uint64_t method = 0;  // a hash of the name without the class
  std::uint64_t owner = 0;   // the same for the class
  std::uint64_t address = 0;
  bool isPlaced = false;  // whether the code told where it is
};

// The machine code of one library, and what is known about its surroundings.
struct CodeSection {
  static constexpr std::uint64_t kAlignment = 16;  // of procedures

  std::uint64_t address = 0;
  std::uint64_t globalPointer = 0;
  std::uint64_t slotsAddress = 0;
  std::vector<GlobalSlot> slots;
  // The addresses in the following come out together with the code.
  std::vector<CodeFunction> functions;
  std::vector<std::uint64_t> procedures;  // where they start, in order
  std::vector<std::uint32_t> words;
};

// Codes Alpha machine code, in either direction. Every instruction is a word of 4 bytes, and
// is coded as a series of units: the operation, then its registers, then its constant.
class CodeCoder {
 public:
  explicit CodeCoder(SymbolCoder& coder);

  /// The words come out in place; everything else must be there before.
  void code(CodeSection& section);

 private:
  static constexpr std::size_t kMaxUnits = 10;
  static constexpr std::size_t kRegisters = 32;
  static constexpr std::size_t kMatches = 4;

  // The kinds of units. Each has a model.
  enum Unit : std::size_t {
    kOperation,
    kFunction,
    kFirstRegister,
    kSecondRegister,
    kOperand,
    kResult,
    kHighByte,
    kLowByte,
    kSlotHigh,
    kSlotLow,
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
    std::uint8_t isLabel = 0;     // whether an earlier branch leads here
    std::uint8_t resolved = 0;    // the first of these branches
    std::uint64_t operation = 0;  // hash of what it does, without its registers and constants
    std::uint64_t registers = 0;
    std::uint64_t skeleton = 0;  // omits registers and addresses
    std::uint64_t all = 0;       // hash of everything
    std::size_t callee = 0;      // the number of the procedure that it calls, or 0
  };

  // A procedure that code in the same library may call directly.
  struct Callee {
    std::uint64_t address = 0;
    std::uint32_t entry = 0;         // where calls go, relative to the start, in instructions
    bool isComing = false;           // then the address is not known yet
    std::vector<std::size_t> calls;  // those that have to be completed when it is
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
  std::size_t codeOtherFunction(std::size_t number, bool wasSkipped);
  void beginProcedure();
  std::uint32_t codeWord(std::uint32_t word);
  void codeLabels();
  std::uint32_t codeOperation(std::uint32_t operation);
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
  std::uint32_t codeSlot(std::uint32_t value, std::uint32_t a);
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
  std::array<std::optional<BlendedSymbolModel>, kUnits> models_;
  Contexts contexts_;

  void addRoleContexts();
  std::array<std::size_t, 5> unitAspects(std::span<const Hint> hints) const;
  std::array<std::uint64_t, 34> fieldClues() const;

  // Each step of the network predicts an instruction field. It sees the earlier fields
  // and facts about the registers, branches and the instructions that came before.
  std::span<const float> forecast(Unit unit);
  static constexpr std::uint32_t kValues = 256;
  static constexpr std::uint32_t kFactValues = 2048;
  static constexpr std::uint32_t kTokens = kUnits * (kValues + 1) + 16 * kFactValues;
  SequenceNetwork network_{
      {.tokens = kTokens, .cells = 32, .horizon = 64, .rate = 0.002f, .outputRate = 0.025f}};
  std::array<std::size_t, kUnits> outputs_{};
  std::vector<std::uint32_t> tokens_;

  // This network sees entire instructions, so the same number of steps covers
  // several times as much code.
  SequenceNetwork operationNetwork_{
      {.tokens = 49152, .cells = 48, .horizon = 48, .rate = 0.002f, .outputRate = 0.02f}};
  std::size_t operationOutput_ = operationNetwork_.addOutput(64);
  std::array<std::uint64_t, 56> operationClues() const;
  std::span<const float> forecastOperation();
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
  FieldScores<64, 44> offsetScores_;
  FieldMatch<64> offsetMatch_;
  std::span<const float> offsetChances_;
  std::span<const float> forecastOffset();
  void learnOffset(std::uint32_t value);

  static constexpr std::size_t kCandidates = 96;
  struct SlotUse {
    std::uint32_t reg = 32;
    std::size_t latest = 0, count = 0;
    bool included = false;
  };
  std::vector<SlotUse> slotUse_;
  std::vector<std::size_t> recentSlots_;
  std::vector<std::size_t> candidates_;
  FieldScores<kCandidates, 24> slotScores_;
  std::span<const float> slotChances_;
  std::array<float, kValues> slotForecast_{};
  void chooseSlots(std::uint32_t a, std::span<const Hint> guesses, std::uint64_t owner);
  std::span<const float> forecastSlot(Unit unit);
  void rememberSlot(std::uint32_t id, std::uint32_t reg);
  // The symbol table says which slot identities can occur in the library.
  using Prefixes = std::array<bool, 512>;
  std::vector<Prefixes> possible_;

  CodeSection* section_ = nullptr;
  std::unordered_map<std::uint32_t, std::uint32_t> slotOf_;  // by identity
  std::uint64_t address_ = 0;                                // of the current instruction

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
  std::uint64_t method_ = 0;        // of the current procedure, or 0

  // Procedures are numbered in the order in which they turn up. Number 0 is not used.
  std::vector<Callee> callees_;
  std::vector<std::size_t> called_;    // those called before, the latest first
  std::vector<std::size_t> uncalled_;  // those not called yet, in order
  std::vector<std::size_t> coming_;    // those that calls refer to, but that have not come up
  std::uint64_t recentRanks_ = 0;
  std::uint64_t recentEntries_ = 0;
  std::uint64_t calledHere_ = 0;
  bool isCalled_ = false;  // whether there were calls to the current procedure before it
  std::unordered_map<std::uint64_t, std::size_t> calleeAfter_;  // by situation
  std::size_t libraryStart_ = 0;  // where the current library starts in history_

  std::vector<std::size_t> pending_;  // branches to places that have not come up yet

  std::array<std::uint64_t, kRegisters> values_{};        // hash of how the contents came about
  std::array<std::uint32_t, kRegisters> lastConstant_{};  // the last one used with the register
  std::unordered_map<std::uint32_t, std::uint64_t> stack_;
  std::array<std::uint32_t, 3> lastSlots_{};
  std::vector<char> isUsed_;       // for each slot: whether the code has used it
  std::size_t lastFirstUse_ = 0;   // the slot that was used for the first time most recently
  std::size_t lastLocalSlot_ = 0;  // the same for those without a name
  std::uint32_t firstUses_ = 0;    // whether the latest ones were next to each other
  std::unordered_map<std::uint64_t, std::array<std::uint32_t, 4>> slotsAfter_;  // by situation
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
