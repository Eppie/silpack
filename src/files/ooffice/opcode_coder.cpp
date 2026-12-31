#include "files/ooffice/opcode_coder.h"

#include <algorithm>
#include <array>

#include "core/hash.h"

namespace silpack::ooffice {
namespace {

using namespace x86;
using std::uint64_t;

constexpr std::size_t kOpcodes = 512;
constexpr std::size_t kLiveSets = 1 << kRegisters;

constexpr CandidateScorer::Options registerOptions(std::size_t features) {
  return {.features = features, .initialProbability = 1.0f / kRegisters};
}

/// Whether an opcode that starts with these five bits ends in the number of a register.
bool endsInRegister(std::uint32_t prefix) {
  const std::uint32_t top = prefix & 0b11111;
  return (top >= 0b01000 && top < 0b01100) || top == 0b10111;  // inc, dec, push, pop, mov
}

/// Where the function is in giving back its room on the stack.
enum class StackLevel : std::uint8_t { kEmpty, kFrame, kArguments, kBelowFrame, kCount };
StackLevel stackLevel(const Machine& machine) {
  if (machine.depth() == 0) return StackLevel::kEmpty;
  if (machine.depth() == machine.frameDepth()) return StackLevel::kFrame;
  return machine.depth() > machine.frameDepth() ? StackLevel::kArguments : StackLevel::kBelowFrame;
}

}  // namespace

OpcodeCoder::OpcodeCoder(FieldCoder& coder, const X86InstructionState& state)
    : coder_(coder),
      state_(state),
      opcodeRegisters_(registerOptions(kRegisterFeatures)),
      registers_(registerOptions(kRegisterFeatures)),
      bases_(registerOptions(kRegisterFeatures)),
      opcode_({.name = "opcode",
               .sets = {256, 64, kLiveSets, CodeHistory::kLengthLevels, CodeHistory::kLengthLevels, 1024, 128,
                        64, 45, 256},
               .tableBits = 20,
               .scorer = &opcodeRegisters_,
               .usesCandidates = endsInRegister,
               .usesForecast = true,
               .correctForecast = true}),
      register_({.name = "register",
                 .bits = 3,
                 .sets = {kOpcodes, kLiveSets, 256, CodeHistory::kLengthLevels, CodeHistory::kLengthLevels,
                          33, 72, 64},
                 .scorer = &registers_,
                 .usesForecast = true,
                 .correctForecast = true}),
      operand_({.name = "operand",
                .bits = 5,
                .sets = {kOpcodes, kLiveSets, 256, CodeHistory::kLengthLevels, CodeHistory::kLengthLevels, 9,
                         72, 64},
                .tableBits = 19,
                .scorer = &bases_,
                .usesForecast = true,
                .correctForecast = true}),
      sib_({.name = "sib", .sets = {256}, .tableBits = 16}) {}

template <typename Value>
FieldModel::Guess OpcodeCoder::guess(std::size_t match, Value value) const {
  const CodeInstruction* const expected = state_.history.expected(match);
  if (!expected) return {};
  return {value(*expected, match >= CodeHistory::kExactMatches), state_.history.situation(match)};
}

void OpcodeCoder::describeRegisters(CandidateScorer& scorer, uint64_t kind, uint64_t rankedKind,
                                    bool isBase) {
  if (coder_.isDryRun()) return;
  const Machine& m = state_.machine;
  const CodeInstruction &a = state_.last(1), &b = state_.last(2), &c = state_.last(3), &d = state_.last(4);
  const uint64_t unreadWrites = m.unreadWritesByRank();
  const std::array<uint64_t, 10> situations = {
      hashOf({rankedKind, a.canonical}),
      hashOf({rankedKind, a.canonical, b.canonical}),
      hashOf({rankedKind, a.canonical, b.canonical, c.canonical}),
      hashOf({rankedKind, a.canonical, b.canonical, c.canonical, d.canonical}),
      hashOf({rankedKind, a.canonical, b.canonical, c.canonical, d.canonical, state_.last(5).canonical,
              state_.last(6).canonical}),
      hashOf({rankedKind, unreadWrites}),
      hashOf({rankedKind, unreadWrites, a.canonical}),
      hashOf({rankedKind, a.opcode, b.opcode, c.opcode}),
      hashOf({rankedKind, unreadWrites, a.opcode, b.opcode}),
      hashOf({rankedKind, unreadWrites, a.canonical, b.canonical}),
  };

  features_.clear();
  for (int i = 0; i < kRegisters; ++i) {
    const auto r = static_cast<uint64_t>(i);
    if (i == kEsp) {
      // As a base, this number means that a SIB follows.
      const uint64_t name = isBase ? 777 : 778;
      for (std::size_t j = 0; j < kRegisterFeatures - situations.size(); ++j)
        features_.push_back(hashOf({kind, name}));
      for (const uint64_t situation : situations) features_.push_back(hashOf({situation, name}));
      continue;
    }
    const uint64_t identity = m.identity(i), hasUnreadWrite = m.hasUnreadWrite(i), rank = m.rank(i),
                   writer = m.writer(i);
    const uint64_t uses = m.uses(i), user = m.lastUser(i), age = atMost(m.age(i), 10);
    features_.insert(features_.end(),
                     {
                         hashOf({kind, r}),
                         hashOf({kind, rank}),
                         hashOf({kind, hasUnreadWrite, r, uses}),
                         hashOf({kind, age, rank}),
                         hashOf({r, rank, writer, uses}),
                         hashOf({r, rank, a.opcode, hasUnreadWrite}),
                         hashOf({kind, r, writer}),
                         hashOf({r, rank, hasUnreadWrite, age, uses}),
                         hashOf({kind, identity, hasUnreadWrite}),
                         hashOf({kind, identity, hasUnreadWrite, a.canonical}),
                         hashOf({kind, identity, hasUnreadWrite, rank}),
                         hashOf({kind, r, hasUnreadWrite, rank, writer}),
                         hashOf({kind, hasUnreadWrite, rank, writer, a.opcode}),
                         hashOf({kind, r, hasUnreadWrite, rank, a.opcode}),
                         hashOf({kind, identity, rank, unreadWrites, hasUnreadWrite}),
                         hashOf({kind, identity, r, hasUnreadWrite, state_.functionStart}),
                         hashOf({kind, uses, rank, age}),
                         hashOf({kind, uses, writer, user}),
                         hashOf({kind, uses, identity, a.canonical}),
                         hashOf({kind, uses, rank, user, a.opcode}),
                         hashOf({kind, identity, rank, hasUnreadWrite, a.canonical, b.canonical}),
                         hashOf({kind, r, writer, hasUnreadWrite, rank, a.canonical}),
                     });
    for (const uint64_t situation : situations) features_.push_back(hashOf({situation, rank}));
  }
  static constexpr std::array<std::uint32_t, kRegisters> kNumbers = {0, 1, 2, 3, 4, 5, 6, 7};
  scorer.describe(kNumbers, features_, 3);
}

std::uint8_t OpcodeCoder::codeOpcodeByte(std::uint8_t byte, std::uint32_t soFar) {
  const Machine& m = state_.machine;
  const CodeInstruction &a = state_.last(1), &b = state_.last(2), &c = state_.last(3), &d = state_.last(4),
                        &e = state_.last(5), &f = state_.last(6), &g = state_.last(7), &h = state_.last(8);
  const bool isSecondByte = (soFar & 0xFF) == kTwoByteEscape;
  const std::uint32_t position = state_.current.position;
  const uint64_t s = soFar;
  const uint64_t call = state_.lastCalls[0], sinceCall = atMost(state_.sinceCall, 12);
  const uint64_t label = static_cast<uint64_t>(state_.labelReferences);
  const uint64_t labelAhead = atMost(state_.labels.distance(position), 12);
  const uint64_t distance = atMost(state_.labels.distance(position), 20);
  const uint64_t restore = static_cast<uint64_t>(m.nextToRestore());
  const uint64_t level = static_cast<uint64_t>(stackLevel(m));
  const uint64_t pushes = static_cast<uint64_t>(m.pushes());
  const uint64_t instructions = static_cast<uint64_t>(m.instructions());
  const uint64_t written = static_cast<uint64_t>(m.lastWritten());
  const uint64_t callers = state_.knownFromCallers();
  const uint64_t unreadWriteOrigins = m.unreadWriteOrigins();

  describeRegisters(opcodeRegisters_, s, s, false);
  const auto expected = [&](const CodeInstruction& x, bool isLoose) -> int {
    if (x.hasOtherPrefix) return -1;
    if (x.has16BitOperands && soFar == 0) return kOperandSizePrefix;
    if (isSecondByte) return x.opcode >= kTwoByte ? x.opcode - kTwoByte : -1;
    if (x.opcode >= kTwoByte) return kTwoByteEscape;
    // A loose match tells the role of the register, not which one it is.
    if (isLoose && endsInRegister(x.opcode >> 3)) return (x.opcode & ~7) | m.registerAt(x.registerRank);
    return x.opcode;
  };
  return static_cast<std::uint8_t>(coder_.code(
      opcode_, byte,
      {.contexts =
           {hashOf({s, a.form}), hashOf({s, a.form, b.form}), hashOf({s, a.form, b.form, c.form}),
            hashOf({s, a.form, b.form, c.form, d.form}), hashOf({s, a.form, b.form, c.form, d.form, e.form}),
            hashOf({s, a.form, b.form, c.form, d.form, e.form, f.form, g.form, h.form}), hashOf({s, a.full}),
            hashOf({s, a.full, b.full}), hashOf({s, a.full, b.full, c.full}),
            hashOf({s, a.full, b.full, c.full, d.full, e.full, f.full}),
            hashOf({s, a.opcode, b.opcode, c.opcode}),
            hashOf({s, a.opcode, b.opcode, c.opcode, d.opcode, e.opcode}),
            hashOf({s, a.opcode, b.opcode, c.opcode, d.opcode, e.opcode, f.opcode, g.opcode, h.opcode}),
            hashOf({s, a.opcode, pushes, atMost(state_.sinceCall, 6)}), hashOf({s, call, sinceCall, a.form}),
            hashOf({s, m.flags(), a.form}), hashOf({s, labelAhead, a.opcode, label}),
            hashOf({s, label, state_.isAfterFlowEnd, a.form}), hashOf({s, m.identity(kEax), a.form}),
            hashOf({s, m.unreadWrites(), a.opcode}), hashOf({s, m.unreadWrites(), a.opcode, b.opcode, label}),
            hashOf({s, restore, level, a.opcode, callers}),
            hashOf({s, atMost(instructions, 30), a.opcode, b.opcode}),
            hashOf({s, level, m.unreadWrites(), restore, a.opcode, callers}),
            hashOf({s, state_.isAfterFlowEnd && label == 0, 16 - position % 16}),
            hashOf({s, m.identity(kEcx), a.form}),
            hashOf({s, a.form, b.opcode, m.unreadWrites(), labelAhead}), hashOf({s, a.full, call, sinceCall}),
            hashOf({s, state_.labels.branch(), distance}),
            hashOf({s, state_.labels.branch(), labelAhead, a.form}),
            hashOf({s, distance == 1, a.form, b.form}), hashOf({s, distance == 1, a.opcode}),
            hashOf({s, distance == 1, m.unreadWrites()}), hashOf({s, distance == 1, m.flags()}),
            hashOf({s, distance, a.canonical}),
            // Within this function, or this part of the file.
            hashOf({s, state_.functionStart, a.form}), hashOf({s, state_.functionStart, a.opcode, b.opcode}),
            hashOf({s, position >> 14, a.form}),
            // Skipping some instructions.
            hashOf({s, b.form, c.form, 1}), hashOf({s, a.form, c.form, 2}), hashOf({s, a.form, d.form, 3}),
            hashOf({s, state_.formsSinceBreak}), hashOf({s, state_.opcodesSinceBreak, m.unreadWrites()}),
            hashOf({s, unreadWriteOrigins}), hashOf({s, unreadWriteOrigins, a.form}),
            hashOf({s, written, written < kRegisters ? m.identity(m.lastWritten()) : 0, a.opcode}),
            hashOf({s, m.argument(0), pushes, a.opcode}),
            hashOf({s, a.form, state_.labels.distance(position)}),
            hashOf(
                {s, a.opcode, static_cast<uint64_t>(a.frameOffset), static_cast<uint64_t>(a.displacement)}),
            hashOf({s, a.full, b.form, c.form}), hashOf({s, unreadWriteOrigins, a.opcode, pushes}),
            hashOf({s, a.canonical, b.canonical, 5}), hashOf({s, a.canonical, b.canonical, c.canonical, 5}),
            hashOf({s, a.canonical, b.canonical, c.canonical, d.canonical}),
            hashOf({s, m.unreadWritesByRank(), a.canonical, 6}), hashOf({s, m.argument(2), 7}),
            hashOf({s, distance, sinceCall}), hashOf({s, distance, sinceCall, call}),
            hashOf({s, m.flags(), 8}), hashOf({s, b.form, 9}), hashOf({s, state_.base(), 10}),
            hashOf({s, b.full, m.identity(kEcx), distance})},
       .guesses = {guess(0, expected), guess(1, expected), guess(2, expected), guess(3, expected),
                   guess(4, expected), guess(5, expected)},
       .sets = {a.opcode & 0xFFu,
                atMost(state_.labels.distance(position), 15) + (state_.isAfterFlowEnd ? 16 : 0) +
                    (label > 0 ? 32 : 0),
                m.unreadWrites(), state_.history.lengthLevel(), state_.history.looseLengthLevel(),
                (b.opcode & 0xFFu) + 256 * (soFar == 0     ? 0
                                            : isSecondByte ? 2
                                                           : 1),
                atMost(state_.sinceCall, 15) * 8 + atMost(pushes, 7), atMost(instructions, 63),
                restore * static_cast<std::size_t>(StackLevel::kCount) + level, c.opcode & 0xFFu}}));
}

std::uint8_t OpcodeCoder::codeModRm(std::uint8_t modRm) {
  const auto reg = static_cast<std::uint32_t>(regOf(modRm));
  const auto operand = static_cast<std::uint32_t>(modOf(modRm) << 3 | rmOf(modRm));
  const auto join = [](std::uint32_t r, std::uint32_t o) {
    return static_cast<std::uint8_t>((o >> 3) << 6 | r << 3 | (o & 7));
  };
  if (extendsOpcode(state_.current.opcode)) {
    const std::uint32_t r = codeRegister(reg, -1);
    return join(r, codeOperand(operand, static_cast<int>(r)));
  }
  // What the operand is says a lot about which register goes with it.
  const std::uint32_t o = codeOperand(operand, -1);
  return join(codeRegister(reg, static_cast<int>(o)), o);
}

std::uint32_t OpcodeCoder::codeRegister(std::uint32_t reg, int operand) {
  const Machine& m = state_.machine;
  const CodeInstruction &x = state_.current, &a = state_.last(1), &b = state_.last(2), &c = state_.last(3),
                        &d = state_.last(4), &e = state_.last(5), &f = state_.last(6);
  const auto rest = static_cast<uint64_t>(operand + 1);
  const uint64_t opcode = hashOf({x.opcode, x.has16BitOperands});
  const uint64_t s = hashOf({opcode, rest});
  const uint64_t written = static_cast<uint64_t>(m.lastWritten()), pushes = static_cast<uint64_t>(m.pushes());
  const uint64_t labelAhead = atMost(state_.labels.distance(x.position), 12);
  const uint64_t unreadWriteOrigins = m.unreadWriteOrigins();
  uint64_t other = 0;  // the identity of the register in the operand
  if (operand >= 0) {
    const int mod = operand >> 3, rm = operand & 7;
    other = m.identity(rm);
    const bool isStack = mod != 3 && rm == kEsp;
    const uint64_t ranked = hashOf({opcode, static_cast<uint64_t>(mod), isStack ? 9 : m.rank(rm)});
    // Pool register allocation across objects with the same addressing mode.
    // The field model can still distinguish their individual identities.
    describeRegisters(registers_, hashOf({opcode, mod == 3, isStack}), ranked, false);
  } else {
    registers_.skip();
  }

  const bool isExtension = extendsOpcode(x.opcode);
  const auto expected = [&](const CodeInstruction& i, bool isLoose) {
    if (i.opcode != x.opcode || i.modRm < 0) return -1;
    return isLoose && !isExtension ? m.registerAt(i.registerRank) : i.reg();
  };
  return coder_.code(register_, reg,
                     {.contexts = {hashOf({s, a.form}),
                                   hashOf({s, a.form, b.form}),
                                   hashOf({s, a.form, b.form, c.form}),
                                   hashOf({s, a.form, b.form, c.form, d.form}),
                                   hashOf({s, a.form, b.form, c.form, d.form, e.form, f.form}),
                                   hashOf({s, a.full}),
                                   hashOf({s, a.full, b.full}),
                                   hashOf({s, a.full, b.full, c.full}),
                                   hashOf({s, a.full, b.full, c.full, d.full, e.full}),
                                   hashOf({s, m.unreadWrites()}),
                                   hashOf({s, m.unreadWrites(), a.form}),
                                   hashOf({s, a.opcode, b.opcode}),
                                   hashOf({s, a.opcode, b.opcode, c.opcode, d.opcode}),
                                   s,
                                   hashOf({s, written}),
                                   hashOf({s, written, m.unreadWrites(), a.opcode}),
                                   hashOf({s, state_.lastCalls[0], atMost(state_.sinceCall, 12)}),
                                   hashOf({s, atMost(m.instructions(), 20), a.form}),
                                   hashOf({s, unreadWriteOrigins}),
                                   hashOf({s, unreadWriteOrigins, a.form}),
                                   hashOf({s, other}),
                                   hashOf({s, other, a.form}),
                                   hashOf({s, other, m.unreadWrites()}),
                                   hashOf({s, other, written, a.opcode}),
                                   hashOf({s, m.flags(), a.opcode}),
                                   hashOf({s, pushes, written, a.opcode}),
                                   hashOf({s, labelAhead, a.opcode}),
                                   hashOf({s, state_.functionStart}),
                                   hashOf({s, state_.functionStart, a.form}),
                                   hashOf({s, m.known()}),
                                   hashOf({s, m.known(), m.unreadWrites()}),
                                   hashOf({s, state_.formsSinceBreak}),
                                   hashOf({s, b.form, c.form}),
                                   hashOf({s, a.form, c.form})},
                      .guesses = {guess(0, expected), guess(1, expected), guess(2, expected),
                                  guess(3, expected), guess(4, expected), guess(5, expected)},
                      .sets = {x.opcode, m.unreadWrites(), a.opcode & 0xFFu, state_.history.lengthLevel(),
                               state_.history.looseLengthLevel(), rest, written * 8 + atMost(pushes, 7),
                               atMost(m.instructions(), 63)}});
}

std::uint32_t OpcodeCoder::codeOperand(std::uint32_t operand, int reg) {
  const Machine& m = state_.machine;
  const CodeInstruction &x = state_.current, &a = state_.last(1), &b = state_.last(2), &c = state_.last(3),
                        &d = state_.last(4), &e = state_.last(5), &f = state_.last(6);
  const auto extension = static_cast<uint64_t>(reg + 1);
  const uint64_t s = hashOf({x.opcode, x.has16BitOperands, extension});
  const uint64_t written = static_cast<uint64_t>(m.lastWritten()), pushes = static_cast<uint64_t>(m.pushes());
  const uint64_t labelAhead = atMost(state_.labels.distance(x.position), 12);
  const uint64_t unreadWriteOrigins = m.unreadWriteOrigins();
  const uint64_t eax = m.identity(kEax), ecx = m.identity(kEcx), edx = m.identity(kEdx),
                 ebx = m.identity(kEbx), ebp = m.identity(kEbp), esi = m.identity(kEsi),
                 edi = m.identity(kEdi);
  describeRegisters(bases_, s, s, true);

  const auto expected = [&](const CodeInstruction& i, bool isLoose) {
    if (i.opcode != x.opcode || i.modRm < 0) return -1;
    const bool hasRole = isLoose && !hasSib(i.modRm) && !(i.mod() == 0 && i.rm() == kEbp);
    return i.mod() << 3 | (hasRole ? m.registerAt(i.operandRank) : i.rm());
  };
  return coder_.code(operand_, operand,
                     {.contexts = {hashOf({s, a.form}),
                                   hashOf({s, a.form, b.form}),
                                   hashOf({s, a.form, b.form, c.form}),
                                   hashOf({s, a.form, b.form, c.form, d.form}),
                                   hashOf({s, a.form, b.form, c.form, d.form, e.form, f.form}),
                                   hashOf({s, a.full}),
                                   hashOf({s, a.full, b.full}),
                                   hashOf({s, a.full, b.full, c.full}),
                                   hashOf({s, a.full, b.full, c.full, d.full, e.full}),
                                   hashOf({s, m.unreadWrites()}),
                                   hashOf({s, m.unreadWrites(), a.form}),
                                   hashOf({s, a.opcode, b.opcode}),
                                   hashOf({s, a.opcode, b.opcode, c.opcode, d.opcode}),
                                   s,
                                   hashOf({s, written}),
                                   hashOf({s, written, m.unreadWrites(), a.opcode}),
                                   hashOf({s, state_.lastCalls[0], atMost(state_.sinceCall, 12)}),
                                   hashOf({s, atMost(m.instructions(), 20), a.form}),
                                   hashOf({s, unreadWriteOrigins}),
                                   hashOf({s, unreadWriteOrigins, a.form}),
                                   hashOf({s, eax, ecx}),
                                   hashOf({s, esi, edi}),
                                   hashOf({s, eax, ecx, edx}),
                                   hashOf({s, esi, edi, ebx, ebp}),
                                   hashOf({s, m.flags(), a.opcode}),
                                   hashOf({s, pushes, written, a.opcode}),
                                   hashOf({s, labelAhead, a.opcode}),
                                   hashOf({s, state_.functionStart}),
                                   hashOf({s, state_.functionStart, a.form}),
                                   hashOf({x.opcode, m.unreadWrites(), a.opcode}),
                                   hashOf({s, state_.formsSinceBreak}),
                                   hashOf({s, b.form, c.form}),
                                   hashOf({s, a.form, c.form}),
                                   hashOf({s, a.form, m.unreadWrites(), ecx})},
                      .guesses = {guess(0, expected), guess(1, expected), guess(2, expected),
                                  guess(3, expected), guess(4, expected), guess(5, expected)},
                      .sets = {x.opcode, m.unreadWrites(), a.opcode & 0xFFu, state_.history.lengthLevel(),
                               state_.history.looseLengthLevel(), extension, written * 8 + atMost(pushes, 7),
                               atMost(m.instructions(), 63)}});
}

std::uint8_t OpcodeCoder::codeSib(std::uint8_t sib) {
  const Machine& m = state_.machine;
  const CodeInstruction &x = state_.current, &a = state_.last(1), &b = state_.last(2);
  const uint64_t s = hashOf({x.opcode, static_cast<uint64_t>(x.modRm)});
  const auto expected = [&](const CodeInstruction& i, bool /*isLoose*/) {
    return i.opcode == x.opcode && i.modRm == x.modRm ? i.sib : -1;
  };
  return static_cast<std::uint8_t>(coder_.code(
      sib_, sib,
      {.contexts = {s, hashOf({s, a.form}), hashOf({s, a.form, b.form}), hashOf({s, m.unreadWrites()}),
                    static_cast<uint64_t>(x.modRm) & 0b11000111, hashOf({s, a.full}),
                    hashOf({s, m.identity(kEax), m.identity(kEcx), m.identity(kEdx)}),
                    hashOf({s, m.unreadWrites(), a.opcode})},
       .guesses = {guess(0, expected), guess(1, expected), guess(2, expected)},
       .sets = {static_cast<std::size_t>(x.modRm)}}));
}

}  // namespace silpack::ooffice
