#include "files/ooffice/x86_instruction_state.h"

#include "core/hash.h"

namespace silpack::ooffice {
namespace {

using namespace x86;

// Where a run of instructions since the last break started.
enum Break : std::uint64_t { kCall = 0, kLabel = 1, kFunction = 2 };

constexpr std::uint64_t kPaddingForm = 0xBAD;
constexpr std::uint32_t kAlignment = 16;  // of functions

/// Whether it does nothing, and is there to align what follows.
bool isFiller(const Instruction& x) {
  constexpr int kEdiEdi = 0xFF, kEcxEcx = 0x49;
  return x.opcode == 0x90 || (x.opcode == 0x8B && x.modRm == kEdiEdi) ||
         (x.opcode == 0x8D && x.modRm == kEcxEcx && x.displacement == 0);
}

}  // namespace

void X86InstructionState::enterFunction(std::uint32_t start) {
  if (function != kNoFunction) functions[function].usesObject = machine.usesObject();
  functionStart = start;
  machine.enterFunction();
  startedAt = history.size();
  labels.clear();
  variables.clear();
  casePlaces.clear();
  isAfterFlowEnd = true;
  labelReferences = 0;
  formsSinceBreak = opcodesSinceBreak = kFunction;
  lastJump = 0;
  isInSwitch_ = false;
}

void X86InstructionState::beginInstruction(std::uint32_t position) {
  current = {};
  current.position = position;
  labelReferences = 0;
  if (const JumpLabels::Label* const label = labels.at(position)) {
    labelReferences = label->references;
    // The registers are as they were at the jump, unless the code also continues here.
    if (isAfterFlowEnd) {
      machine.restore(label->machine);
    } else {
      Machine::Snapshot merged = machine.snapshot();
      merged.depth = label->machine.depth;
      machine.restore(merged);
    }
    labels.removeUpTo(position);
    machine.forgetPushes();
    formsSinceBreak = opcodesSinceBreak = kLabel;
    current.isLabel = true;
  } else if (isAfterFlowEnd && isInSwitch_) {
    // Nothing is known to jump here, so it must be a case of a switch.
    machine.restore(beforeSwitch_);
  }
  if (isAfterFlowEnd || current.isLabel) casePlaces.push_back({position, isAfterFlowEnd, current.isLabel});
}

void X86InstructionState::endInstruction(int popped) {
  CodeInstruction& x = current;
  x.form = hashOf({x.opcode, static_cast<std::uint64_t>(x.modRm), x.has16BitOperands, x.hasOtherPrefix});
  x.canonical = canonicalForm();
  x.registerRank = machine.rank(x.modRm >= 0 ? x.reg() : x.opcode & 7);
  if (x.modRm >= 0) x.operandRank = machine.rank(x.rm());
  const bool jumpsWithin = isRelative(x.opcode) && !isCall(x.opcode) && !x.isTailCall;
  std::uint64_t immediate = static_cast<std::uint64_t>(x.immediate);
  if (isRelative(x.opcode) || x.holdsFunction) immediate = x.destination - (jumpsWithin ? x.position : 0);
  if (jumpsWithin && x.destination >= JumpLabels::kForward)
    immediate = static_cast<std::uint64_t>(x.immediate) + static_cast<std::uint64_t>(x.length());
  x.full = hashOf({x.form, static_cast<std::uint64_t>(x.sib),
                   static_cast<std::uint64_t>(x.isInFrame ? x.frameOffset : x.displacement), immediate});

  const Machine::Identity object = machine.identity(kEcx);
  const bool passesObject = machine.hasUnreadWrite(kEcx);
  if (isInMemory(x.modRm) && !x.isInFrame) {
    lastDisplacements_[base()] = static_cast<std::uint64_t>(x.displacement);
    fields_[base()].access(x.displacement, x.form, static_cast<std::uint32_t>(history.size()));
  }
  machine.execute(x, popped);

  ++sinceCall;
  if (isCall(x.opcode) || x.isIndirectCall()) {
    if (isCall(x.opcode) && passesObject) lastMethods_[object] = x.destination;
    lastCalls = {x.destination, lastCalls[0], lastCalls[1]};
    sinceCall = 0;
  }
  if (isCall(x.opcode) || x.opcode == 0xFF) formsSinceBreak = opcodesSinceBreak = kCall;
  formsSinceBreak = hashOf({formsSinceBreak, x.form});
  opcodesSinceBreak = hashOf({opcodesSinceBreak, x.opcode});

  const bool isSwitch = x.isIndirectJump() && x.sib >= 0;
  hasLeftFunction_ = isReturn(x.opcode) || x.isTailCall || (x.isIndirectJump() && !isSwitch);
  if (isSwitch) {
    beforeSwitch_ = machine.snapshot();
    isInSwitch_ = true;
  }
  if (x.isInFrame) variables.access(x.frameOffset, x.form, static_cast<std::uint32_t>(history.size()));
  if (jumpsWithin) {
    if (x.destination > x.position)
      labels.add(x.destination, machine, x, static_cast<std::uint32_t>(history.size()));
    lastJump = x.destination;
  }
  isAfterFlowEnd = x.endsFallthrough() || (isAfterFlowEnd && !x.isLabel && isFiller(x));
  history.add(x);
}

void X86InstructionState::skipPadding(std::uint8_t byte) {
  current.opcode = byte;
  current.form = current.full = current.canonical = kPaddingForm;
  history.add(current);
}

bool X86InstructionState::isFunctionComplete(std::uint32_t position) const {
  return isAfterFlowEnd && labels.empty() &&
         (position % kAlignment == 0 || (hasLeftFunction_ && !isInSwitch_));
}

std::size_t X86InstructionState::knownFromCallers() const {
  if (function == kNoFunction) return 0;
  const FunctionTable::Function& f = functions[function];
  if (f.references == 0) return 0;
  return 1 +
         (f.popped == FunctionTable::kUnknown ? 0u
          : f.popped == 0                     ? 1u
                                              : 2u) +
         (f.isGivenObject ? 2u : 0u);
}

std::uint32_t X86InstructionState::lastMethod(Machine::Identity object) const {
  const auto found = lastMethods_.find(object);
  return found == lastMethods_.end() ? kNoFunction : found->second;
}

const AccessedPlaces& X86InstructionState::fields(Machine::Identity pointer) const {
  static const AccessedPlaces kNone;
  const auto found = fields_.find(pointer);
  return found == fields_.end() ? kNone : found->second;
}

std::uint64_t X86InstructionState::lastDisplacement(Machine::Identity base) const {
  const auto found = lastDisplacements_.find(base);
  return found == lastDisplacements_.end() ? ~std::uint64_t{0} : found->second;
}

std::uint64_t X86InstructionState::canonicalForm() const {
  const CodeInstruction& x = current;
  const std::uint64_t opcode = x.opcode;
  const bool endsInRegister = (opcode >= 0x40 && opcode < 0x60) || (opcode >= 0xB8 && opcode < 0xC0);
  if (endsInRegister) return hashOf({opcode & 0xF8, machine.rank(static_cast<int>(opcode & 7))});
  const std::uint64_t start = hashOf({opcode, x.has16BitOperands, x.hasOtherPrefix});
  if (x.modRm < 0) return start;

  constexpr std::uint64_t kInMemory = 16, kNoBase = 40, kExtension = 20;
  std::uint64_t operand = machine.rank(x.rm());
  if (hasSib(x.modRm)) {
    operand = kInMemory + (rmOf(x.sib) == kEsp ? 0 : machine.rank(rmOf(x.sib)));
  } else if (x.mod() == 0 && x.rm() == kEbp) {
    operand = kNoBase;
  }
  const std::uint64_t reg =
      extendsOpcode(x.opcode) ? kExtension + static_cast<std::uint64_t>(x.reg()) : machine.rank(x.reg());
  return hashOf({start, static_cast<std::uint64_t>(x.mod()), operand, reg});
}

}  // namespace silpack::ooffice
