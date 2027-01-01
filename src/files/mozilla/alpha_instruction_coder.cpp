#include "files/mozilla/alpha_instruction_coder.h"

#include <algorithm>

#include "core/attributes.h"
#include "core/hash.h"
#include "files/mozilla/alpha.h"

namespace silpack::mozilla {
namespace {

using std::uint32_t;
using std::uint64_t;

constexpr int kMatchTableBits = 22;

}  // namespace

SILPACK_MINSIZE AlphaInstructionCoder::AlphaInstructionCoder(SymbolCoder& coder) : coder_(coder) {
  matches_[0].minLength = 4;
  matches_[1].minLength = 12;
  matches_[2].minLength = 6;
  matches_[3].minLength = 14;
  matches_[2].ignoresRegisters = matches_[3].ignoresRegisters = true;
  for (Match& match : matches_) match.lastSeen.resize(std::size_t{1} << kMatchTableBits);
  history_.resize(16);
}

void AlphaInstructionCoder::code(CodeSection& section, progress::Stream& progress) {
  section_ = &section;
  gotReferences_.beginLibrary(section.gotEntries);
  pending_.clear();
  nextProcedure_ = 0;
  nextFunction_ = 0;
  lastFunction_ = 0;
  procedure_ = {};
  calls_.beginLibrary();
  libraryStart_ = history_.size();
  address_ = section.address;
  for (uint32_t& word : section.words) {
    codeStart();
    guide_.start(procedure_.methodNameHash, procedure_.classNameHash);
    word = codeWord(word);
    guide_.finish(word);
    finishWord(word);
    address_ += 4;
    progress.advance(4);
  }
}

std::optional<Hint> AlphaInstructionCoder::hintFrom(const Match& match, Unit unit) const {
  if (match.position == 0) return std::nullopt;
  const Past& guess = history_[match.position];
  const std::size_t group =
      std::min<std::size_t>(match.length, 31) * 4 + std::min<std::size_t>(match.misses, 3);
  if (unit == kOpcodeToken) return Hint{guess.opcodeToken, group};
  if (unit == kLabel) return Hint{guess.isLabel, group};
  if (unit == kResolved) return Hint{guess.resolved, group};
  if (unit > kResolved) return std::nullopt;
  // Exact matches must agree up to this field. Matches on the instruction
  // skeleton need only agree on the operation.
  const auto end = guess.units.begin() + static_cast<std::ptrdiff_t>(current_.count);
  const auto compared = match.ignoresRegisters && current_.count > 0 ? guess.units.begin() + 1 : end;
  if (guess.count <= current_.count || !std::equal(guess.units.begin(), compared, current_.units.begin()))
    return std::nullopt;
  return Hint{guess.units[current_.count], group};
}

uint32_t AlphaInstructionCoder::codeUnit(Unit unit, uint32_t value) {
  return codeUnit(unit, value, matchHints(unit));
}

std::array<Hint, AlphaInstructionCoder::kMatches> AlphaInstructionCoder::matchHints(Unit unit) const {
  std::array<Hint, kMatches> hints;
  for (std::size_t i = 0; i < kMatches; ++i) hints[i] = hintFrom(matches_[i], unit).value_or(Hint());
  return hints;
}

void AlphaInstructionCoder::initializeModel(Unit unit, std::size_t hintCount, std::size_t forecastCount,
                                            bool useFieldNetwork) {
  struct Shape {
    int bits, tableBits;
  };
  static constexpr std::array<Shape, kUnits> kShapes = {{{6, 19}, {8, 18}, {5, 19}, {5, 19}, {8, 19}, {5, 19},
                                                         {8, 18}, {8, 19}, {8, 18}, {8, 18}, {5, 14}, {8, 17},
                                                         {8, 18}, {8, 15}, {1, 17}, {8, 18}, {2, 14}, {1, 16},
                                                         {1, 18}, {4, 16}, {1, 16}, {2, 14}, {8, 14}}};
  static constexpr std::array<std::size_t, 5> kMixerContextSizes = {64, 128, 32, 256, 256};
  models_[unit].emplace(ContextMixingSymbolModel::Options{
      .bits = kShapes[unit].bits,
      .contexts = contexts_.values().size(),
      .hints = hintCount,
      .mixerContextSizes = {kMixerContextSizes.begin(), kMixerContextSizes.end()},
      .tableBits = kShapes[unit].tableBits - 1,
      .forecasts = forecastCount,
      .correctForecast = true,
      .feedbackFraction = 0.5f,
      .normalize = true});
  if (useFieldNetwork) outputs_[unit] = network_.addOutputHead(std::size_t{1} << kShapes[unit].bits);
}

uint32_t AlphaInstructionCoder::codeUnit(Unit unit, uint32_t value, std::span<const Hint> hints) {
  const bool slotField = unit == kGotEntryHigh || unit == kGotEntryLow;
  const uint32_t slotPrefix = unit == kGotEntryLow ? current_.units[3] : GotReferenceModel::kNoPrefix;
  const bool useFieldNetwork =
      unit <= kLowByte || unit == kResolved || unit == kForward || unit == kLabel || unit == kBranchLow;
  const bool registerField =
      unit == kFirstRegister || unit == kSecondRegister || unit == kOperand || unit == kResult;
  const bool offsetField = unit == kLowByte;
  // Each unit has a fixed number of forecasts. For a literal operand the
  // second forecast stays empty instead of scoring the registers.
  const bool useHistory = unit <= kGotEntryLow || unit == kResolved || unit == kBranchLow;
  const std::size_t forecastCount = useHistory + std::size_t{useFieldNetwork || slotField} +
                                    (registerField || offsetField || unit == kOpcodeToken);
  const bool scoreRegister = registerField && (unit != kOperand || current_.units[1] < 128);

  if (registerField || unit == kFunction || unit == kLabel || unit == kResolved || unit == kLowByte ||
      unit == kHighByte)
    addRoleContexts();
  if (!models_[unit]) initializeModel(unit, hints.size(), forecastCount, useFieldNetwork);
  ContextMixingSymbolModel& model = *models_[unit];

  // The model reads these spans until the final bit of the field.
  std::array<std::span<const float>, 3> forecasts{};
  if (useFieldNetwork)
    forecasts[0] = forecast(unit);
  else if (slotField)
    forecasts[0] = gotReferences_.forecast(slotPrefix);
  if (unit == kOpcodeToken) forecasts[1] = forecastOpcodeToken();
  if (scoreRegister) forecasts[1] = forecastRegister(unit);
  if (offsetField) forecasts[1] = forecastOffset();

  if (useHistory) {
    const auto base = (scoreRegister || unit == kOpcodeToken) ? forecasts[1] : forecasts[0];
    forecasts[forecastCount - 1] = forecastFromHistory(unit, base);
  }

  const auto mixerContextIds = unitMixerContextIds(hints);
  const auto predictions = std::span(forecasts).first(forecastCount);
  if (unit == kOpcodeToken)
    model.begin(contexts_.values(), hints, mixerContextIds, predictions, operationClues());
  else
    model.begin(contexts_.values(), hints, mixerContextIds, predictions, fieldClues());

  if (slotField) {
    value =
        guide_.code(coder_, model, static_cast<uint32_t>(unit), value, gotReferences_.possible(slotPrefix));
  } else if (unit <= kLowByte || (unit == kRare && current_.count > 0)) {
    value = guide_.code(coder_, model, static_cast<uint32_t>(unit), value);
  } else {
    value = coder_.codeWith(model, value);
  }

  if (useHistory) valueMemory_[unit].update(value);
  if (unit == kOpcodeToken) operationNetwork_.learn(value);
  if (scoreRegister) registers_.learn(value);
  if (offsetField) learnOffset(value);
  if (useFieldNetwork) network_.learn(value);
  tokens_.push_back(static_cast<uint32_t>(unit) * kValues + value);
  if (unit < kFirstOutside) current_.units[current_.count++] = static_cast<std::uint8_t>(value);
  return value;
}

uint32_t AlphaInstructionCoder::codeWord(uint32_t word) {
  current_ = {};
  for (std::size_t i = 1; i < kLongest; ++i) {
    operations_[i] = hashOf({operations_[i - 1], past(i).operationHash});
    all_[i] = hashOf({all_[i - 1], past(i).all});
  }
  codeLabels();

  // Fold common, fixed instructions into the opcode. This keeps register and
  // offset models focused on fields with choices and spends fewer prediction
  // steps on padding and global-pointer maintenance. Real operations in this
  // range can still occur in data embedded in the text section.
  const auto high = [&](uint32_t reg, uint64_t pc) {
    return kLoadAddressHigh << 26 | kGlobalPointer << 21 | reg << 16 |
           (static_cast<uint32_t>((section_->globalPointer - pc + 0x8000) >> 16) & 0xffff);
  };
  const uint32_t low = kLoadAddress << 26 | kGlobalPointer << 21 | kGlobalPointer << 16 |
                       (static_cast<uint32_t>(section_->globalPointer - pointerBase_) & 0xffff);
  constexpr uint32_t ret = kJump << 26 | kZero << 21 | kReturnAddress << 16 | 0x8001;
  constexpr uint32_t call = kJump << 26 | kReturnAddress << 21 | kProcedureValue << 16 | 0x4000;
  const std::array<uint32_t, 7> fixed{
      kNoOperation1, kNoOperation2, high(kReturnAddress, afterCall_), high(kProcedureValue, address_), low,
      ret,           call};
  uint32_t op = word >> 26;
  for (uint32_t i = 0; i < fixed.size(); ++i) {
    if (fixed[i] == word) op = i + 1;
  }
  // Some instructions almost always assign the same role to an operand.
  // Let the operation itself identify the most common cases.
  constexpr uint32_t none = 32;
  struct FixedField {
    uint32_t token, operation, base = none, first = none, function = 256;
    bool fits(uint32_t word) const {
      if ((word >> 26) != operation) return false;
      if (base != 32 && field(word, 16, 5) != base) return false;
      if (first != 32 && field(word, 21, 5) != first) return false;
      return function == 256 || (field(word, 12, 1) << 7 | field(word, 5, 7)) == function;
    }
  };
  constexpr FixedField choices[] = {
      {25, kLoadQuad, kGlobalPointer}, {27, kLoadQuad, kStackPointer},
      {28, kStoreQuad, kStackPointer}, {29, kLoadAddress, kStackPointer},
      {30, kLoadAddress, kZero},       {31, kLoadAddressHigh, kZero},
      {32, 0x11, none, kZero, 0x20},   {33, 0x11, none, kZero, 0xa0},
      {36, kBranch, none, kZero},      {37, kBranchToSubroutine, none, kReturnAddress},
      {43, kLoadLong, kStackPointer},  {47, kStoreLong, kStackPointer}};
  if (op > fixed.size()) {
    for (const auto& choice : choices) {
      if (choice.fits(word)) {
        op = choice.token;
        break;
      }
    }
  }
  uint32_t operation = codeOpcodeToken(op);
  current_.opcodeToken = static_cast<std::uint8_t>(operation);
  if (operation && operation <= fixed.size()) {
    const bool isFixed = codeExpected(word == fixed[operation - 1], hashOf({operation, 0xffff}));
    // Leave register fields at their usual positions in a native instruction.
    if (!isFixed) {
      current_.units[--current_.count] = 0;
    } else {
      if (operation == 3) pointerBase_ = afterCall_;
      if (operation == 4) pointerBase_ = address_;
      return fixed[operation - 1];
    }
  }
  FixedField known{0, operation};
  if (operation >= choices[0].token && operation < kFirstBranch) {
    for (const auto& choice : choices) {
      if (choice.token != operation) continue;
      if (codeExpected(choice.fits(word), hashOf({operation, 0xffff}))) known = choice;
      current_.units[--current_.count] = 0;
      break;
    }
  }
  operation = known.operation;
  current_.units[0] = static_cast<std::uint8_t>(operation);
  const auto implicit = [&](uint32_t v) {
    current_.units[current_.count++] = static_cast<std::uint8_t>(v);
    return v;
  };
  const uint32_t function = known.function != 256 ? implicit(known.function) : codeFunction(word, operation);
  const uint64_t kind = hashOf({operation, function});
  // Knowing the base distinguishes stack spills, global references and
  // object fields before choosing the register that holds the data.
  if (baseFirst(operation)) {
    const uint32_t b = known.base != none ? implicit(known.base)
                                          : codeRegister(kSecondRegister, field(word, 16, 5), operation, 0);
    const uint32_t a = codeRegister(kFirstRegister, field(word, 21, 5), kind, b);
    return operation << 26 | a << 21 | b << 16 | codeConstant(field(word, 0, 16), operation, a, b);
  }
  const uint32_t a = known.first != none
                         ? implicit(known.first)
                         : codeRegister(kFirstRegister, field(word, 21, 5), operation, function);
  const uint32_t result = operation << 26 | a << 21;
  if (operation >= kFirstBranch) return result | codeBranch(field(word, 0, 21), operation, a);

  if (isInteger(operation)) {
    const uint32_t operand = codeOperand(field(word, 13, 8), kind, a);
    return result | operand << 13 | field(function, 7, 1) << 12 | field(function, 0, 7) << 5 |
           codeRegister(kResult, field(word, 0, 5), kind, hashOf({a, operand}));
  }
  const uint32_t b = codeRegister(kSecondRegister, field(word, 16, 5), kind, a);
  if (isFloat(operation)) {
    return result | b << 16 | function << 5 | codeRegister(kResult, field(word, 0, 5), kind, hashOf({a, b}));
  }
  return result | b << 16 | function << 14 | codeJumpHint(field(word, 0, 14), function, b);
}

uint32_t AlphaInstructionCoder::codeOpcodeToken(uint32_t operation) {
  const Past &p1 = past(1), &p2 = past(2);
  const uint64_t label = current_.isLabel + current_.resolved * 2u;
  const uint64_t place = address_ / 4 % 4;
  const uint64_t call = std::min<std::size_t>(sinceCall_, 12);
  contexts_.start({kOpcodeToken});
  contexts_.add({p1.operationHash});
  contexts_.add({operations_[2]});
  contexts_.add({operations_[3]});
  contexts_.add({operations_[4]});
  contexts_.add({operations_[6]});
  contexts_.add({all_[1]});
  contexts_.add({all_[2]});
  contexts_.add({all_[3]});
  contexts_.add({all_[4]});
  contexts_.add({all_[6]});
  contexts_.add({p1.operationHash, p1.registers});
  contexts_.add({operations_[2], p1.registers, p2.registers});
  contexts_.add({place, operations_[2]});
  contexts_.add({std::min<std::size_t>(sinceStart_, 20), frameSize_, p1.operationHash});
  contexts_.add({call, operations_[2]});
  contexts_.add({lastWritten_, writtenBefore_, p1.operationHash});
  contexts_.add({label, operations_[2]});
  contexts_.add({label, p1.operationHash, p1.registers});
  contexts_.add({arguments_, p1.operationHash});
  contexts_.add({arguments_, call, gotReferences_.recent()[0]});
  contexts_.add({p1.operationHash, label, std::min<std::size_t>(pending_.size(), 2), place});
  contexts_.add({unread_[0], unread_[1], p1.operationHash});
  contexts_.add({values_[lastWritten_]});
  contexts_.add({p2.all, p1.operationHash});
  contexts_.add({p2.operationHash, past(3).operationHash, call});
  contexts_.add({procedure_.methodNameHash, std::min<std::size_t>(sinceStart_, 100)});
  contexts_.add({procedure_.methodNameHash, operations_[3]});
  contexts_.add({procedure_.methodNameHash != 0, isCalled_, std::min<std::size_t>(sinceStart_, 30), p1.all});
  const uint32_t raw = index() > 0 ? section_->words[index() - 1] : 0;
  const uint32_t prefix = raw >> 26 >= kFirstBranch ? raw >> 21 : raw >> 16;
  const bool padding = raw == kNoOperation1 || raw == kNoOperation2;
  contexts_.add({prefix, place, call, label});
  contexts_.add({padding, place, label, p1.operationHash});
  contexts_.add({prefix, sinceStart_ == 0, p1.operationHash});
  contexts_.add({p1.operationHash, values_[unread_[0]], label});
  contexts_.add({p1.operationHash, values_[unread_[1]], label});
  contexts_.add({label, call, place, pending_.empty(), arguments_});
  contexts_.add({label, call, lastWritten_, unread_[0], arguments_});
  contexts_.add({label, call, p1.operationHash, arguments_});
  contexts_.add({operations_[3], arguments_, place});
  contexts_.add({operations_[3], lastWritten_, unread_[0]});
  contexts_.add({place, all_[3]});
  // Include the prologue, call and restore phases, even for skipped padding.
  {
    const auto& r = registers_.roles();
    const uint64_t role = r.recent(1), pair = r.recent(2), age = r.branchAge;
    const auto phase = hashOf({r.unrestored(), r.called, r.restored > 0});
    contexts_.add({r.recent(3), place, label});
    contexts_.add({pair, r.operand});
    contexts_.add({role, arguments_, r.pending, place});
    contexts_.add({role, phase, arguments_});
    contexts_.add({role, label, age, place});
    contexts_.add({phase, r.inputs, p1.operationHash, call});
    contexts_.add({r.recent(4), r.bank});
    contexts_.add({label, arguments_, r.origins[unread_[0]], r.origins[unread_[1]], role});
  }
  return codeUnit(kOpcodeToken, operation);
}

uint32_t AlphaInstructionCoder::codeFunction(uint32_t word, uint32_t operation) {
  const Past& p1 = past(1);
  const auto addAll = [&](uint64_t high) {
    contexts_.start({kFunction, operation, high});
    contexts_.add({0});
    contexts_.add({p1.operationHash});
    contexts_.add({operations_[2]});
    contexts_.add({operations_[3]});
    contexts_.add({operations_[4]});
    contexts_.add({all_[1]});
    contexts_.add({all_[2]});
    contexts_.add({all_[3]});
    contexts_.add({all_[4]});
    contexts_.add({p1.operationHash, p1.registers});
    contexts_.add({lastWritten_, p1.operationHash});
    contexts_.add({std::min<std::size_t>(sinceCall_, 12), p1.operationHash});
  };
  const auto codeRare = [&](uint32_t value) {
    contexts_.start({kRare, operation});
    contexts_.add({calleeIsKnown_, unread_[0]});
    contexts_.add({p1.operationHash, unread_[0], unread_[1]});
    contexts_.add({all_[1]});
    contexts_.add({all_[2], arguments_});
    return codeUnit(kRare, value);
  };
  if (isInteger(operation)) {
    addAll(0);
    return codeUnit(kFunction, field(word, 12, 1) << 7 | field(word, 5, 7));
  }
  if (isFloat(operation)) {
    const uint32_t high = codeRare(field(word, 13, 3));
    addAll(high);
    return high << 8 | codeUnit(kFunction, field(word, 5, 8));
  }
  return operation == kJump ? codeRare(field(word, 14, 2)) & 3 : 0;
}

uint32_t AlphaInstructionCoder::codeRegister(Unit unit, uint32_t value, uint64_t kind, uint64_t before) {
  const Past &p1 = past(1), &p2 = past(2), &p3 = past(3);
  contexts_.start({unit, kind});
  contexts_.add({before});
  contexts_.add({before, p1.operationHash, p1.registers});
  contexts_.add({before, p1.operationHash});
  contexts_.add({before, operations_[2]});
  contexts_.add({before, operations_[3]});
  contexts_.add({before, p1.registers, p2.registers});
  contexts_.add({before, operations_[2], p1.registers, p2.registers});
  contexts_.add({before, p1.registers, p2.registers, p3.registers});
  contexts_.add({before, all_[1]});
  contexts_.add({before, all_[2]});
  contexts_.add({before, all_[3]});
  contexts_.add({before, all_[4]});
  contexts_.add({before, lastWritten_, writtenBefore_});
  contexts_.add({before, std::min<std::size_t>(sinceStart_, 20), p1.registers});
  contexts_.add({before, arguments_});
  contexts_.add({before, arguments_, p1.operationHash, p1.registers});
  contexts_.add({0x100});
  contexts_.add({0x101, p1.operationHash, p1.registers});
  contexts_.add({0x102, lastWritten_, writtenBefore_});
  contexts_.add({0x103, all_[2]});
  contexts_.add({before, unread_[0], unread_[1]});
  contexts_.add({before, unread_[0], p1.operationHash});
  contexts_.add({before, values_[lastWritten_]});
  return codeUnit(unit, value);
}

uint32_t AlphaInstructionCoder::codeOperand(uint32_t value, uint64_t kind, uint32_t a) {
  const Past &p1 = past(1), &p2 = past(2);
  contexts_.start({kOperand, kind});
  contexts_.add({a});
  contexts_.add({a, p1.operationHash, p1.registers});
  contexts_.add({a, p1.operationHash});
  contexts_.add({a, operations_[2]});
  contexts_.add({a, p1.registers, p2.registers});
  contexts_.add({a, operations_[2], p1.registers, p2.registers});
  contexts_.add({values_[a]});
  contexts_.add({a, all_[1]});
  contexts_.add({a, all_[2]});
  contexts_.add({a, all_[3]});
  contexts_.add({a, all_[4]});
  contexts_.add({a, lastWritten_, writtenBefore_});
  contexts_.add({a, std::min<std::size_t>(sinceStart_, 20), p1.registers});
  contexts_.add({0x100});
  contexts_.add({0x101, p1.operationHash, p1.registers});
  contexts_.add({0x102, lastWritten_, writtenBefore_});
  contexts_.add({0x103, all_[2]});
  contexts_.add({a, unread_[0], unread_[1]});
  contexts_.add({unread_[0], unread_[1], p1.operationHash});
  return codeUnit(kOperand, value);
}

/// Codes whether something is as it almost always is.
bool AlphaInstructionCoder::codeExpected(bool isExpected, uint64_t about) {
  contexts_.start({kExpected, about});
  contexts_.add({0});
  contexts_.add({past(1).operationHash});
  contexts_.add({all_[1]});
  return codeUnit(kExpected, isExpected) != 0;
}

// The lower bits of a jump are almost always 0 after subtractPredictedJumpHints().
uint32_t AlphaInstructionCoder::codeJumpHint(uint32_t value, uint32_t function, uint32_t b) {
  if (codeExpected(value == 0, hashOf({function, b, calleeIsKnown_}))) return 0;
  const auto addAll = [&](uint64_t part) {
    contexts_.start({kRare, function, b, calleeIsKnown_, part});
    contexts_.add({0});
    contexts_.add({all_[1]});
    contexts_.add({all_[2]});
    contexts_.add({values_[b]});
  };
  addAll(0x100);
  const uint32_t high = codeUnit(kRare, value >> 8) & 0x3F;
  addAll(high);
  return high << 8 | codeUnit(kRare, value & 0xFF);
}

uint32_t AlphaInstructionCoder::codeConstant(uint32_t value, uint32_t operation, uint32_t a, uint32_t b) {
  if (operation == kLoadQuad && b == kGlobalPointer) return codeGotReference(value, a);
  if (a == kGlobalPointer && (operation == kLoadAddressHigh || operation == kLoadAddress))
    return codePointerPart(value, operation, b);

  const Past &p1 = past(1), &p2 = past(2);
  const auto codeByte = [&](Unit unit, uint32_t byte, uint64_t part) {
    contexts_.start({unit, operation, part});
    contexts_.add({a, b == kStackPointer, b == kZero, b == kGlobalPointer});
    contexts_.add({b});
    contexts_.add({a, b});
    contexts_.add({a, b, p1.operationHash});
    contexts_.add({a, b, all_[1]});
    contexts_.add({a, b, all_[2]});
    contexts_.add({a, b, all_[3]});
    contexts_.add({values_[b]});
    contexts_.add({a, values_[b]});
    contexts_.add({values_[b], p1.operationHash});
    contexts_.add({b, lastConstant_[b]});
    contexts_.add({a, b, lastConstant_[b]});
    contexts_.add({a, b, frameSize_});
    contexts_.add({a, b, p1.registers, p1.operationHash, p2.operationHash});
    contexts_.add({a, b, values_[a]});
    contexts_.add({lastConstant_[b], p1.operationHash, p2.operationHash});
    contexts_.add({values_[b], address_ >> 12});
    contexts_.add({values_[b], address_ >> 10, a});
    contexts_.add({a, b, savedAt_[a]});
    contexts_.add({values_[b], lastConstant_[b]});
    return codeUnit(unit, byte);
  };
  const uint32_t high = codeByte(kHighByte, value >> 8, 0x100);
  return high << 8 | codeByte(kLowByte, value & 0xFF, high);
}

// The global pointer has to be set up again after every call. It is always the same, so only the
// distance to it varies.
uint32_t AlphaInstructionCoder::codePointerPart(uint32_t value, uint32_t operation, uint32_t b) {
  const bool isHigh = operation == kLoadAddressHigh;
  if (isHigh) pointerBase_ = b == kReturnAddress ? afterCall_ : address_;
  const uint64_t distance = section_->globalPointer - pointerBase_;
  const auto expected = static_cast<uint32_t>(isHigh ? (distance + 0x8000) >> 16 : distance);
  const uint32_t difference = (value - expected) & 0xFFFF;
  if (codeExpected(difference == 0, hashOf({operation, b}))) return expected & 0xFFFF;
  const auto codeByte = [&](uint32_t byte, uint64_t part) {
    contexts_.start({kRare, operation, b, part});
    for (std::size_t i = 0; i < 4; ++i) contexts_.add({i});
    return codeUnit(kRare, byte);
  };
  const uint32_t high = codeByte(difference >> 8, 0x100);
  return ((high << 8 | codeByte(difference & 0xFF, high)) + expected) & 0xFFFF;
}

void AlphaInstructionCoder::codeStart() {
  current_ = {};
  if (address_ % CodeSection::kAlignment != 0) return;
  auto& procedures = section_->procedures;
  const Past& last = past(1);
  contexts_.start({kStart});
  contexts_.add({ended_, pending_.empty()});
  contexts_.add({ended_, pending_.size(), last.operationHash});
  contexts_.add({last.operationHash, last.registers});
  contexts_.add({std::min<std::size_t>(sinceStart_, 20), last.operationHash});
  const bool starts = nextProcedure_ < procedures.size() && procedures[nextProcedure_] == address_;
  if (!codeUnit(kStart, starts)) return;
  if (nextProcedure_ == procedures.size()) procedures.push_back(address_);
  ++nextProcedure_;
  codeCalledHere();
  previousLength_ = std::min<std::size_t>(sinceStart_, 30);

  codeProcedureSymbols();
  beginProcedure();
}

// Several symbols can share a procedure. Usually the next symbol in
// link order is the one that belongs to the new procedure.
void AlphaInstructionCoder::codeProcedureSymbols() {
  auto& functions = section_->functions;
  procedure_ = {};
  for (std::size_t count = 0;; ++count) {
    const auto isHere = [&](const CodeFunction& function) {
      return !function.isPlaced && function.address == address_;
    };
    const auto found = std::ranges::find_if(functions, isHere);
    const auto number = static_cast<std::size_t>(found - functions.begin());
    enum Choice : uint32_t { kNone, kNext, kSkipped, kLater };
    const bool hasNext = nextFunction_ < functions.size();
    const uint32_t choice = found == functions.end()  ? kNone
                            : number == nextFunction_ ? kNext
                            : number < nextFunction_  ? kSkipped
                                                      : kLater;
    const auto next = hasNext ? functions[nextFunction_] : CodeFunction{};
    const bool sameOwner =
        hasNext && nextFunction_ > 0 && next.classNameHash == functions[nextFunction_ - 1].classNameHash;
    const uint64_t recent = functionChoices_ & 0xFF;
    contexts_.start({kFunctionChoice, count, hasNext, isCalled_});
    contexts_.add({recent & 3});
    contexts_.add({recent});
    contexts_.add({functionChoices_ & 0xFFFF});
    contexts_.add({next.methodNameHash});
    contexts_.add({next.methodNameHash, recent & 15});
    contexts_.add({next.classNameHash, recent & 3});
    contexts_.add({functionChoices_ & 0xFFFFFF});
    contexts_.add({recent & 15, previousLength_});
    contexts_.add({sameOwner, recent & 15});
    const uint32_t coded = codeUnit(kFunctionChoice, choice);
    functionChoices_ = functionChoices_ << 2 | coded;
    if (coded == kNone) break;
    if (coded == kSkipped || coded == kLater) nextFunction_ = codeOtherFunction(number, coded == kSkipped);
    if (nextFunction_ >= functions.size()) break;  // only if the input is damaged
    lastFunction_ = nextFunction_;
    CodeFunction& function = functions[nextFunction_++];
    function.address = address_;
    function.isPlaced = true;
    procedure_ = function;
  }
}

// Symbols are in the order in which the linker first came across them. So if the code of another
// input file refers to a symbol, it comes too early, and is left over until its procedure turns up.
std::size_t AlphaInstructionCoder::codeOtherFunction(std::size_t number, bool wasSkipped) {
  constexpr uint32_t kFar = 255;
  const auto& functions = section_->functions;
  Array<std::size_t> candidates;
  std::size_t likely = 0;  // how many of them are methods of the current class
  if (wasSkipped) {
    const uint64_t classNameHash =
        lastFunction_ < functions.size() ? functions[lastFunction_].classNameHash : 0;
    for (std::size_t i = 0; i < nextFunction_; ++i) {
      if (functions[i].isPlaced) continue;
      const bool isLikely = functions[i].classNameHash == classNameHash;
      candidates.insert(
          isLikely ? candidates.begin() + static_cast<std::ptrdiff_t>(likely) : candidates.end(), i);
      likely += isLikely;
    }
  } else {
    for (std::size_t i = nextFunction_; i < functions.size() && candidates.size() < kFar; ++i) {
      if (!functions[i].isPlaced) candidates.push_back(i);
    }
  }
  const auto rank = std::ranges::find(candidates, number) - candidates.begin();
  contexts_.start({kRare, kFunctionChoice, wasSkipped});
  contexts_.add({0});
  contexts_.add({std::min<std::size_t>(likely, 40)});
  contexts_.add({likely > 0, functionChoices_ & 0xFF});
  contexts_.add({lastRank_});
  const uint32_t coded = codeUnit(kRare, static_cast<uint32_t>(std::min<std::ptrdiff_t>(rank, kFar)));
  lastRank_ = coded;
  current_ = {};
  if (coded < candidates.size() && coded < kFar) return candidates[coded];
  return coder_.codeEvenly(static_cast<uint32_t>(number), 16);
}

void AlphaInstructionCoder::beginProcedure() {
  registers_.reset();
  offsets_ = {};
  stackSlots_ = {};
  nextSlot_ = 0;
  recentOffsets_ = {};
  previousDelta_ = {};
  lastOffsetForRegister_ = {};
  for (uint32_t r = 0; r < kRegisters; ++r) values_[r] = hashOf({r, 0x55});
  unread_ = {kZero, kZero};
  savedAt_.fill(0);
  stack_.clear();
  arguments_ = 0;
  sinceStart_ = 0;
  sinceCall_ = 0;
  ended_ = false;
}

void AlphaInstructionCoder::finishWord(uint32_t word) {
  const uint32_t operation = word >> 26, a = field(word, 21, 5), b = field(word, 16, 5);
  if (operation == kBranch || (operation == kJump && field(word, 14, 2) != 1)) ended_ = true;
  updateValues(word);
  registers_.observe(word);
  ++sinceStart_;
  ++sinceCall_;
  if (operation == kBranchToSubroutine || (operation == kJump && field(word, 14, 2) == 1)) {
    afterCall_ = address_ + 4;
    sinceCall_ = 0;
    arguments_ = 0;
  }

  const bool aboutGlobal =
      a == kGlobalPointer && (operation == kLoadAddress || operation == kLoadAddressHigh);
  if (aboutGlobal || word == kNoOperation1 || word == kNoOperation2)
    return;  // these would only blur the history

  const bool hasFunction = isInteger(operation) || isFloat(operation) || operation == kJump;
  current_.operationHash =
      hashOf({operation, hasFunction ? current_.units[1] : 0u, b == kStackPointer, b == kGlobalPointer});
  current_.registers = hashOf({a, isInteger(operation) && field(word, 12, 1) ? 32 : b,
                               isInteger(operation) || isFloat(operation) ? field(word, 0, 5) : 32});
  current_.all = 0;
  for (std::size_t i = 0; i < current_.count; ++i) current_.all = hashOf({current_.all, current_.units[i]});
  if (operation >= kFirstBranch) current_.all = hashOf({operation, a});
  current_.skeleton = hashOf({current_.operationHash, a == kZero, a == kProcedureValue, a == kStackPointer,
                              operation < kFirstBranch && b == kZero});
  history_.push_back(current_);
  for (Match& match : matches_) updateMatch(match);
}

void AlphaInstructionCoder::updateMatch(Match& match) {
  const auto key = [&](const Past& word) { return match.ignoresRegisters ? word.skeleton : word.all; };
  const std::size_t size = history_.size();
  if (match.position > 0) {
    if (key(history_[match.position]) == key(history_.back())) {
      ++match.length;
      if (match.length > 16) match.misses = 0;
    } else {
      match.length = 0;
      ++match.misses;
    }
    ++match.position;
    if (match.misses > 8) match.position = 0;
  }
  uint64_t hash = 0;
  for (std::size_t age = 1; age <= match.minLength; ++age) hash = hashOf({hash, key(past(age))});
  uint32_t& lastSeen = match.lastSeen[hash >> (64 - kMatchTableBits)];
  if (lastSeen > 0 && (match.position == 0 || match.length < match.minLength)) {
    std::size_t length = 0;
    while (length < 64 && lastSeen > length &&
           key(history_[lastSeen - 1 - length]) == key(history_[size - 1 - length]))
      ++length;
    if (length >= match.minLength) {
      match.position = lastSeen;
      match.length = length;
      match.misses = 0;
    }
  }
  lastSeen = static_cast<uint32_t>(size);
}

// Follows what the registers hold. A hash of how a value was computed stands for the value.
void AlphaInstructionCoder::updateValues(uint32_t word) {
  const uint32_t operation = word >> 26, a = field(word, 21, 5), b = field(word, 16, 5),
                 constant = field(word, 0, 16);
  const auto read = [&](uint32_t source) {
    if (unread_[0] == source)
      unread_ = {unread_[1], 31};
    else if (unread_[1] == source)
      unread_[1] = 31;
  };
  const auto write = [&](uint32_t target, uint64_t value) {
    if (target == kZero) return;
    if (target != unread_[0]) unread_ = {target, unread_[0]};
    values_[target] = value;
    lastConstant_[target] = 0;
    if (target == kGlobalPointer) return;
    if (target >= 16 && target < 22) arguments_ |= 1u << (target - 16);
    if (target == kProcedureValue) arguments_ |= 64;
    if (target != lastWritten_) writtenBefore_ = lastWritten_;
    lastWritten_ = target;
  };
  const bool stores = operation == 0x0D || operation == 0x0E || operation == 0x0F ||
                      (operation >= 0x24 && operation < 0x28) || operation >= 0x2C;
  if (isInteger(operation) || stores) read(a);
  if (operation < kFirstBranch && !(isInteger(operation) && field(word, 12, 1))) read(b);
  if (isInteger(operation)) {
    const bool literal = field(word, 12, 1) == 1;
    const uint64_t right = literal ? field(word, 13, 8) : values_[b];
    const uint32_t function = field(word, 5, 7);
    const bool isMove = operation == 0x11 && function == 0x20 && a == kZero && !literal;
    write(field(word, 0, 5),
          isMove ? right : hashOf({operation, function, a == kZero ? 0 : values_[a], right}));
    return;
  }
  if (isFloat(operation) || operation >= kFirstBranch) return;
  if (operation == kJump) {
    calleeIsKnown_ = false;
    if (field(word, 14, 2) == 1) {
      // Calls keep only some registers.
      const uint64_t called = values_[b];
      for (uint32_t r = 0; r < kRegisters; ++r) {
        if (r < 9 || (r > 15 && r < 26) || r == 27 || r == 28) values_[r] = hashOf({called, r});
      }
    }
    if (field(word, 14, 2) == 1) unread_ = {0, 31};
    return;
  }
  lastConstant_[b] = constant;
  if (operation == kLoadQuad && a == kProcedureValue) calleeIsKnown_ = b == kGlobalPointer;
  if (operation == kLoadAddress || operation == kLoadAddressHigh) {
    if (a == kStackPointer) {
      if (b == kStackPointer && constant >= 0x8000) {
        frameSize_ = 0x10000 - constant;
      }
      return;
    }
    write(a, hashOf({operation, constant, values_[b]}));
  } else if (operation >= 0x0A && operation <= 0x0C) {
    write(a, hashOf({operation, constant, values_[b]}));
  } else if (operation == 0x28 || operation == kLoadQuad) {
    if (b == kStackPointer) {
      const auto found = stack_.find(constant);
      write(a, found == stack_.end() ? hashOf({constant}) : found->second);
    } else if (b == kGlobalPointer) {
      write(a, hashOf({gotReferences_.recent()[0]}));
    } else {
      write(a, hashOf({operation, constant, values_[b]}));
    }
  } else if (operation == 0x2C || operation == 0x2D) {
    if (b == kStackPointer) {
      stack_[constant] = values_[a];
      savedAt_[a] = constant;
    }
  }
}

}  // namespace silpack::mozilla
