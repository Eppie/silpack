#include "files/ooffice/machine.h"

#include <algorithm>

#include "core/hash.h"

namespace silpack::ooffice {
namespace {

using namespace x86;

constexpr std::uint32_t kCallerSaved = 1u << kEax | 1u << kEcx | 1u << kEdx;
constexpr int kLongestProlog = 14;  // instructions
constexpr std::uint32_t kMaxUses = 5;

// Seeds for the hashes, one for each way in which a value can come about.
enum Origin : std::uint64_t {
  kArgument = 0xA40,
  kSavedRegister = 0x5A0,
  kVariable = 0x10CA1,
  kFrameAddress = 0x1EA,
  kMemoryAddress = 0x1EB,
  kGlobal = 0xAB5,
  kNoBase = 0x1D,
  kResult = 0xCA11,
  kSignExtension = 0x99,
  kFunction = 0xF0,
};

bool isMovExtended(std::uint16_t opcode) {
  return opcode == 0x1B6 || opcode == 0x1B7 || opcode == 0x1BE || opcode == 0x1BF;
}
Machine::Identity immediateOf(const CodeInstruction& x) {
  return x.holdsFunction ? hashOf({kFunction, x.destination}) : Machine::constant(x.immediate);
}
bool isRestorable(int r) { return r == kEbx || r >= kEbp; }

}  // namespace

void Machine::enterFunction() {
  unreadWrites_ = 0;
  flags_ = 0;
  identities_ = {};
  identities_[kEcx] = kThis;
  for (const Register r : {kEbx, kEbp, kEsi, kEdi}) identities_[index(r)] = kSavedRegister + index(r);
  depth_ = frameDepth_ = 0;
  framePointer_ = -1;
  contents_.clear();
  for (int i = 1; i <= 4; ++i) contents_[4 * i] = kArgument + static_cast<Identity>(i);
  saved_.clear();
  pushes_ = 0;
  isInProlog_ = true;
  usesObject_ = false;
  instructions_ = 0;
  ++function_;
}

void Machine::restore(const Snapshot& snapshot) {
  depth_ = snapshot.depth;
  framePointer_ = snapshot.framePointer;
  unreadWrites_ = snapshot.unreadWrites;
  flags_ = snapshot.flags;
  identities_ = snapshot.identities;
}

std::uint32_t Machine::unreadWritesByRank() const {
  std::uint32_t bits = 0;
  for (Register r = 0; r < kRegisters; ++r) {
    if (hasUnreadWrite(r)) bits |= 1u << rank(r);
  }
  return bits;
}

std::uint64_t Machine::unreadWriteOrigins() const {
  std::uint64_t hash = 0;
  for (Register r = 0; r < kRegisters; ++r) {
    if (hasUnreadWrite(r)) hash = hashOf({hash, index(r), writer(r)});
  }
  return hash;
}

std::uint32_t Machine::known() const {
  std::uint32_t bits = 0;
  for (Register r = 0; r < kRegisters; ++r) {
    if (identity(r) != 0) bits |= 1u << r;
  }
  return bits;
}

Machine::Identity Machine::content(std::int32_t frameOffset) const {
  const auto found = contents_.find(frameOffset);
  return found == contents_.end() ? 0 : found->second;
}

Machine::Identity Machine::base(int modRm, int sib) const {
  if (!isInMemory(modRm)) return 0;
  const bool hasDisplacement = modOf(modRm) != 0;
  const Register r = hasSib(modRm) ? rmOf(sib) : rmOf(modRm);
  if (r == kEsp) return kFrame;
  if (r == kEbp && !hasDisplacement) return hasSib(modRm) ? kNoBase : kGlobal;
  if (r == kEbp && framePointer_ >= 0) return kFrame;
  return identity(r);
}

Machine::Identity Machine::addressInFrame(std::int32_t frameOffset, std::uint32_t function) {
  return hashOf({kFrameAddress, static_cast<std::uint64_t>(frameOffset), function});
}

void Machine::touch(Register r) {
  const std::uint32_t old = rank(r);
  for (std::uint32_t& other : ranks_) other += other < old;
  ranks_[index(r)] = 0;
}

void Machine::use(Register r) {
  constexpr std::uint16_t kPushEcx = 0x51;  // often just makes room for a variable
  if (r == kEcx && identity(r) == kThis && current_->opcode != kPushEcx) usesObject_ = true;
  touch(r);
  unreadWrites_ &= ~(1u << r);
  uses_[index(r)] = std::min(uses_[index(r)] + 1, kMaxUses);
  lastUsers_[index(r)] = current_->opcode;
}

void Machine::write(Register r, Identity identity) {
  touch(r);
  unreadWrites_ |= 1u << r;
  identities_[index(r)] = identity;
  writers_[index(r)] = current_->form;
  writtenAt_[index(r)] = clock_;
  uses_[index(r)] = 0;
  lastUsers_[index(r)] = 0;
  lastWritten_ = r;
}

void Machine::push(Identity identity) {
  depth_ += 4;
  contents_[-depth_] = identity;
  ++pushes_;
}

void Machine::call(int popped) {
  for (const Register r : {kEax, kEcx, kEdx}) identities_[index(r)] = 0;
  unreadWrites_ &= ~kCallerSaved;
  if (popped == kAllocates) return;
  depth_ -= popped;
  pushes_ = 0;
}

void Machine::execute(const CodeInstruction& x, int popped) {
  current_ = &x;
  lastWritten_ = kRegisters;
  const int opcode = x.opcode;
  const bool inMemory = isInMemory(x.modRm);
  const Register reg = x.modRm >= 0 ? x.reg() : 0;
  const Register rm = x.modRm >= 0 ? x.rm() : 0;

  // The memory operand.
  Identity operand = 0;
  if (inMemory) {
    const Identity base = this->base(x.modRm, x.sib);
    if (x.isInFrame) {
      operand = content(x.frameOffset);
      if (operand == 0) operand = hashOf({kVariable, static_cast<std::uint64_t>(x.frameOffset)});
    } else {
      operand = hashOf({base, static_cast<std::uint64_t>(x.displacement),
                        x.sib >= 0 ? static_cast<std::uint64_t>(x.sib) & 0xF8 : 0});
    }
    if (hasSib(x.modRm)) {
      if (rmOf(x.sib) != kEsp) use(rmOf(x.sib));
      if (regOf(x.sib) != kEsp) use(regOf(x.sib));
    } else {
      use(rm);
    }
  } else if (x.modRm >= 0) {
    operand = identity(rm);
  }

  if (opcode >= 0x50 && opcode < 0x58) {  // push register
    const Register r = opcode - 0x50;
    if (isInProlog_ && isRestorable(r) && !hasUnreadWrite(r)) saved_.push_back(r);
    push(identity(r));
    use(r);
  } else if (opcode >= 0x58 && opcode < 0x60) {  // pop register
    const Register r = opcode - 0x58;
    write(r, content(-depth_));
    depth_ -= 4;
    if (!saved_.empty() && saved_.back() == r) saved_.pop_back();
    use(r);
  } else if (opcode == 0x68 || opcode == 0x6A) {
    push(immediateOf(x));
  } else if (opcode == 0xFF && reg == 6) {
    push(operand);
  } else if ((opcode == 0x81 || opcode == 0x83) && x.modRm == 0xEC) {  // sub esp
    depth_ += x.immediate;
  } else if ((opcode == 0x81 || opcode == 0x83) && x.modRm == 0xC4) {  // add esp
    depth_ -= x.immediate;
    pushes_ = 0;
  } else if (opcode == 0x8B) {
    if (!inMemory) use(rm);
    if (reg == kEsp) {
      if (rm == kEbp && framePointer_ >= 0) depth_ = framePointer_;
    } else {
      write(reg, operand);
      if (reg == kEbp) framePointer_ = x.modRm == 0xEC ? depth_ : -1;
    }
  } else if (opcode == 0x8A || isMovExtended(x.opcode)) {
    write(opcode == 0x8A ? reg & 3 : reg, inMemory ? hashOf({operand, 1}) : operand);
  } else if (opcode == 0x88 || opcode == 0x89) {
    const Register from = opcode == 0x88 ? reg & 3 : reg;
    if (!inMemory) {
      write(rm, identity(from));
    } else if (x.isInFrame) {
      contents_[x.frameOffset] = identity(from);
    }
    use(from);
  } else if (opcode == 0xC6 || opcode == 0xC7) {
    if (x.isInFrame) contents_[x.frameOffset] = immediateOf(x);
  } else if (opcode == 0x8D) {
    if (reg != kEsp) {
      write(reg, x.isInFrame ? addressInFrame(x.frameOffset, function_) : hashOf({kMemoryAddress, operand}));
    } else if (rm == kEbp && framePointer_ >= 0) {
      depth_ = framePointer_ - x.displacement;
    }
  } else if (opcode >= 0xB8 && opcode < 0xC0) {
    write(opcode - 0xB8, immediateOf(x));
  } else if (opcode == 0xA0 || opcode == 0xA1) {
    write(kEax, hashOf({kGlobal, static_cast<std::uint64_t>(x.displacement)}));
  } else if (opcode == 0xA2 || opcode == 0xA3) {
    use(kEax);
  } else if (isCall(x.opcode)) {
    if (popped == kAllocates) depth_ += static_cast<std::int32_t>(identity(kEax));
    call(popped);
    write(kEax, hashOf({kResult, x.destination}));
  } else if (x.isIndirectCall()) {
    call(popped);
    write(kEax, hashOf({kResult, x.destination}));
  } else if (opcode == 0x99) {
    write(kEdx, kSignExtension);
  } else if (opcode == 0xC9) {
    if (framePointer_ >= 0) {
      depth_ = framePointer_ - 4;
      framePointer_ = -1;
    }
  } else {
    executeArithmetic(x, operand);
  }

  // The function starts by saving registers and making room for variables.
  const bool leavesProlog =
      isRelative(x.opcode) || (opcode == 0xFF && reg < 6) || instructions_ > kLongestProlog;
  if (leavesProlog) isInProlog_ = false;
  if (isInProlog_ || instructions_ == 0) frameDepth_ = depth_;
  ++instructions_;
  ++clock_;
}

void Machine::executeArithmetic(const CodeInstruction& x, Identity operand) {
  const auto opcode = static_cast<std::uint64_t>(x.opcode);
  const bool inMemory = isInMemory(x.modRm);
  const Register reg = x.modRm >= 0 ? x.reg() : 0;
  const Register rm = x.modRm >= 0 ? x.rm() : 0;
  const auto immediate = static_cast<std::uint64_t>(x.immediate);

  if ((opcode == 0x32 || opcode == 0x33) && !inMemory && reg == rm) {
    write(reg, constant(0));
  } else if (opcode == 0x84 || opcode == 0x85 || (opcode >= 0x38 && opcode < 0x3C)) {  // test, cmp
    flags_ = hashOf({opcode, operand, identity(reg)});
    use(reg);
    if (!inMemory) use(rm);
  } else if (opcode == 0x3C || opcode == 0x3D || opcode == 0xA8 || opcode == 0xA9) {
    flags_ = hashOf({opcode, immediate});
    use(kEax);
  } else if (opcode >= 0x80 && opcode < 0x84 && reg == 7) {
    flags_ = hashOf({opcode, immediate, inMemory ? operand : 0});
    if (!inMemory) use(rm);
  } else if (opcode >= 0x80 && opcode < 0x84) {
    if (!inMemory) write(rm, hashOf({opcode, index(reg), immediate, operand}));
  } else if (opcode < 0x40 && (opcode & 7) < 4) {
    const bool writesReg = opcode & 2;
    if (writesReg) {
      if (!inMemory) use(rm);
      write(reg, hashOf({opcode, identity(reg)}));
    } else {
      use(reg);
      if (!inMemory) write(rm, hashOf({opcode, operand}));
    }
  } else if (opcode < 0x40 && (opcode & 7) < 6) {
    write(kEax, hashOf({opcode, identity(kEax), immediate}));
  } else if (opcode >= 0x40 && opcode < 0x50) {  // inc, dec
    const auto r = static_cast<Register>(opcode & 7);
    write(r, hashOf({opcode & 0xF8, identity(r)}));
  } else if (opcode >= 0x190 && opcode < 0x1A0) {  // set by condition
    if (!inMemory) write(rm & 3, flags_);
  } else if (opcode == 0xC1 || (opcode >= 0xD0 && opcode < 0xD4)) {  // shifts
    if (!inMemory) write(rm, hashOf({opcode, index(reg), immediate, operand}));
  } else if (opcode == 0xF6 || opcode == 0xF7) {
    if (!inMemory) {
      use(rm);
      if (reg == 2 || reg == 3) write(rm, hashOf({opcode, index(reg), operand}));
      if (reg < 2) flags_ = hashOf({opcode, immediate});
    }
    if (reg >= 4) write(kEax, hashOf({opcode, index(reg), identity(kEax)}));
  } else if (opcode == 0x1AF || opcode == 0x69 || opcode == 0x6B) {  // multiply
    write(reg, hashOf({opcode, identity(reg)}));
  }
}

}  // namespace silpack::ooffice
