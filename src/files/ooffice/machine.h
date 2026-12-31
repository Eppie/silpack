#pragma once

#include <array>
#include <cstdint>
#include <unordered_map>

#include "core/array.h"
#include "core/x86/instruction.h"

namespace silpack::ooffice {

// An instruction, and what the model makes of it.
struct CodeInstruction : x86::Instruction {
  /// Whether the memory operand is in the stack frame of the function. If so, frameOffset says
  /// where, counted from the return address: arguments are above it, local variables below.
  bool isInFrame = false;
  std::int32_t frameOffset = 0;
  /// Where a jump goes, or the number of the function that is called.
  std::uint32_t destination = 0;
  /// Whether this jumps to another function.
  bool isTailCall = false;
  /// Whether the immediate is the address of a function, which `destination` tells the number of.
  bool holdsFunction = false;
  /// Whether `destination` is the number of a function, or kNoFunction.
  bool refersToFunction() const { return x86::isCall(opcode) || isTailCall || holdsFunction; }
  /// Whether an earlier instruction jumps here.
  bool isLabel = false;

  // Hashes of more or less of the instruction.
  std::uint64_t form = 0;       // the opcode and the registers, but no numbers
  std::uint64_t canonical = 0;  // the same, with registers named by how recently they were used
  std::uint64_t full = 0;       // everything

  // The ranks of its registers before it: the one it names on its own, and the one of the operand.
  std::uint32_t registerRank = 0;
  std::uint32_t operandRank = 0;
};

// Follows what the code does to the registers and the stack, as far as that can be told
// without running it: which registers hold something that is still to be used, where their
// contents came from, and how far the stack pointer has moved.
//
// An "identity" is a hash that describes how a value came about, such as "loaded from offset 8 of
// the object that this points to". Equal identities mean values of the same kind.
class Machine {
 public:
  using Identity = std::uint64_t;
  using Register = int;

  /// The identity of the address of anything in the stack frame.
  static constexpr Identity kFrame = 0x5353;
  static constexpr Identity kThis = 0x7415;

  // What stays known about a register when a jump leads elsewhere.
  struct Snapshot {
    std::int32_t depth = 0;
    std::int32_t framePointer = -1;
    std::uint32_t unreadWrites = 0;
    std::uint64_t flags = 0;
    std::array<Identity, x86::kRegisters> identities{};
  };

  void enterFunction();
  /// `popped` is how many bytes of arguments a called function removes from the stack.
  void execute(const CodeInstruction& x, int popped);
  /// What a function that makes room on the stack "pops": the number in eax, the wrong way round.
  static constexpr int kAllocates = -1;

  Snapshot snapshot() const { return {depth_, framePointer_, unreadWrites_, flags_, identities_}; }
  void restore(const Snapshot& snapshot);

  // Registers.

  Identity identity(Register r) const { return identities_[index(r)]; }
  /// Whether something was put into it that has not been used yet.
  bool hasUnreadWrite(Register r) const { return unreadWrites_ >> r & 1; }
  std::uint32_t unreadWrites() const { return unreadWrites_; }
  /// The same as unreadWrites(), but bit 0 is the most recently used register, and so on.
  std::uint32_t unreadWritesByRank() const;
  /// How many other registers have been used more recently.
  std::uint32_t rank(Register r) const { return ranks_[index(r)]; }
  Register registerAt(std::uint32_t rank) const {
    Register r = 0;
    while (this->rank(r) != rank) ++r;
    return r;
  }
  /// The form of the instruction that wrote to it, and how many instructions ago that was.
  std::uint64_t writer(Register r) const { return writers_[index(r)]; }
  std::uint32_t age(Register r) const { return clock_ - writtenAt_[index(r)]; }
  /// How often it was used since, up to a limit, and the last opcode that did.
  std::uint32_t uses(Register r) const { return uses_[index(r)]; }
  std::uint64_t lastUser(Register r) const { return lastUsers_[index(r)]; }
  /// Hash of registers with unread writes and their writers.
  std::uint64_t unreadWriteOrigins() const;
  /// The register that the last instruction wrote to, or kRegisters.
  Register lastWritten() const { return lastWritten_; }
  /// Whether the function has used what its caller left in ecx.
  bool usesObject() const { return usesObject_; }
  /// The registers with a known identity, as bits.
  std::uint32_t known() const;

  /// What the last comparison compared.
  std::uint64_t flags() const { return flags_; }

  // The stack.

  /// How far the stack pointer is below the return address.
  std::int32_t depth() const { return depth_; }
  /// The same right after the function made room for its variables.
  std::int32_t frameDepth() const { return frameDepth_; }
  /// How far ebp is below the return address, or -1 if it does not point into the frame.
  std::int32_t framePointer() const { return framePointer_; }
  /// What is at an offset from the return address; 0 if unknown.
  Identity content(std::int32_t frameOffset) const;
  /// What was pushed: 0 is the latest.
  Identity argument(int i) const { return content(4 * i - depth_); }
  /// How many values were pushed since the last call or label.
  int pushes() const { return pushes_; }
  void forgetPushes() { pushes_ = 0; }
  /// The register that the function should restore next, or kRegisters.
  Register nextToRestore() const { return saved_.empty() ? x86::kRegisters : saved_.back(); }

  // Memory operands.

  /// The identity of the base of the memory operand. The displacement need not be known yet.
  Identity base(int modRm, int sib) const;
  static Identity constant(std::int32_t value) {
    return Identity{0xC0457} << 32 | static_cast<std::uint32_t>(value);
  }
  static bool isConstant(Identity identity) { return identity >> 32 == 0xC0457; }
  static Identity addressInFrame(std::int32_t frameOffset, std::uint32_t function);

  /// Instructions executed in this function.
  int instructions() const { return instructions_; }
  std::uint32_t function() const { return function_; }

 private:
  static std::size_t index(Register r) { return static_cast<std::size_t>(r); }
  void touch(Register r);
  void use(Register r);
  void write(Register r, Identity identity);
  void push(Identity identity);
  void call(int popped);
  void executeArithmetic(const CodeInstruction& x, Identity operand);

  std::array<Identity, x86::kRegisters> identities_{};
  std::array<std::uint32_t, x86::kRegisters> ranks_{0, 1, 2, 3, 4, 5, 6, 7};
  std::array<std::uint64_t, x86::kRegisters> writers_{};
  std::array<std::uint32_t, x86::kRegisters> writtenAt_{};
  std::array<std::uint32_t, x86::kRegisters> uses_{};
  std::array<std::uint64_t, x86::kRegisters> lastUsers_{};
  std::uint32_t unreadWrites_ = 0;
  std::uint64_t flags_ = 0;
  Register lastWritten_ = x86::kRegisters;

  std::int32_t depth_ = 0;
  std::int32_t frameDepth_ = 0;
  std::int32_t framePointer_ = -1;
  std::unordered_map<std::int32_t, Identity> contents_;
  Array<Register> saved_;
  int pushes_ = 0;
  bool isInProlog_ = true;
  bool usesObject_ = false;

  std::uint32_t clock_ = 0;
  int instructions_ = 0;
  std::uint32_t function_ = 0;  // counts them
  const CodeInstruction* current_ = nullptr;
};

}  // namespace silpack::ooffice
