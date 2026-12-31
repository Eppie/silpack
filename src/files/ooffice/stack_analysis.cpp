#include "files/ooffice/stack_analysis.h"

#include <algorithm>

#include "files/ooffice/function_table.h"
#include "files/ooffice/machine.h"
#include "files/ooffice/pe_image.h"

namespace silpack::ooffice {
namespace {

using namespace x86;
using Kind = CodeListing::Item::Kind;

constexpr int kMaxPopped = 256;
constexpr int kMaxRounds = 12;
constexpr std::uint16_t kPushEcx = 0x51;
constexpr std::uint32_t kComparesWithPage = 0x0010003D;  // cmp eax, 1000h

bool isStackArithmetic(const Instruction& x, int modRm) {
  return (x.opcode == 0x81 || x.opcode == 0x83) && x.modRm == modRm;
}

}  // namespace

StackAnalysis::StackAnalysis(ByteView image, std::uint32_t base, const CodeListing& listing) {
  readReturns(image, listing);
  certain_ = popped_;
  for (int round = 0; round < kMaxRounds; ++round) {
    const std::size_t before = popped_.size();
    walk(image, base, listing);
    countVotes(round < 2 ? 3 : round < 4 ? 2 : 1);
    if (round > 6 && popped_.size() == before) break;
  }
}

int StackAnalysis::popped(std::uint32_t place) const {
  const auto found = popped_.find(place);
  return found == popped_.end() ? FunctionTable::kUnknown : found->second;
}

void StackAnalysis::readReturns(ByteView image, const CodeListing& listing) {
  std::uint32_t function = 0;
  bool isOpen = false;
  for (const CodeListing::Item& item : listing.items) {
    const Instruction& x = item.instruction;
    if (item.startsFunction) {
      function = x.position;
      isOpen = true;
    }
    if (item.kind != Kind::kInstruction) continue;
    if (x.isIndirectJump() && x.sib < 0) isOpen = false;  // whatever it jumps to returns
    if (isOpen && isReturn(x.opcode)) {
      popped_[function] = x.immediate & 0xFFFF;
      isOpen = false;
    }
    if (x.opcode == kPushEcx && readLe32(image, x.position + 1) == kComparesWithPage) {
      popped_[x.position] = Machine::kAllocates;
      if (x.position == function) isOpen = false;
    }
  }
}

void StackAnalysis::simplify(Depth& depth) const {
  eraseIf(depth.calls, [&](std::uint32_t call) {
    const auto found = popped_.find(call);
    if (found == popped_.end()) return false;
    depth.known -= std::max(found->second, 0);
    return true;
  });
}

void StackAnalysis::vote(std::uint32_t place, std::int32_t total, int times) {
  if (total % times != 0) return;
  const int each = total / times;
  if (each >= 0 && each <= kMaxPopped && each % 4 == 0) ++votes_[place][each];
}

void StackAnalysis::equate(const Depth& a, const Depth& b) {
  if (a.isLost || b.isLost) return;
  Array<std::uint32_t> calls = a.calls;
  for (const std::uint32_t call : b.calls) {
    const auto same = std::find(calls.begin(), calls.end(), call);
    if (same == calls.end()) return;
    calls.erase(same);
  }
  std::int32_t total = a.known - b.known;
  std::map<std::uint32_t, int> unknown, uncertain;
  for (const std::uint32_t call : calls) {
    const auto found = popped_.find(call);
    if (found == popped_.end()) {
      ++unknown[call];
    } else {
      total -= std::max(found->second, 0);
      if (!certain_.contains(call)) ++uncertain[call];
    }
  }
  if (unknown.size() == 1) {
    vote(unknown.begin()->first, total, unknown.begin()->second);
  } else if (unknown.empty()) {
    for (const auto& [call, times] : uncertain) vote(call, total + times * popped_[call], times);
  }
}

void StackAnalysis::countVotes(int needed) {
  votes_.forEach([&](const auto& item) {
    const auto& [place, votes] = item;
    int most = 0, all = 0, winner = 0;
    for (const auto& [value, count] : votes) {
      all += count;
      if (count > most) {
        most = count;
        winner = value;
      }
    }
    const bool isClear = all >= needed && most * 3 >= all * 2;
    if (isClear || (popped_.contains(place) && most * 2 > all)) popped_[place] = winner;
  });
  votes_.clear();
}

void StackAnalysis::walk(ByteView image, std::uint32_t base, const CodeListing& listing) {
  Depth depth;
  std::map<std::uint32_t, Depth> labels;
  std::int32_t framePointer = -1;
  std::int32_t eax = 0;
  bool isAfterFlowEnd = true;
  const auto forget = [&] {
    depth = {};
    labels.clear();
    framePointer = -1;
  };
  const auto jumpTo = [&](std::uint32_t target, std::uint32_t position) {
    if (target <= position) return;
    const auto [label, isNew] = labels.try_emplace(target, depth);
    if (!isNew) equate(label->second, depth);
  };

  for (const CodeListing::Item& item : listing.items) {
    const Instruction& x = item.instruction;
    if (item.kind != Kind::kInstruction) {
      isAfterFlowEnd = true;
      if (item.kind == Kind::kPadding) forget();
      continue;
    }
    const auto label = labels.find(x.position);
    if (label != labels.end()) {
      if (!isAfterFlowEnd) equate(depth, label->second);
      if (isAfterFlowEnd || depth.isLost || depth.calls.size() > label->second.calls.size())
        depth = label->second;
    } else if (item.startsFunction) {
      forget();
    }
    isAfterFlowEnd = x.endsFallthrough();

    const int opcode = x.opcode;
    const int reg = x.modRm >= 0 ? x.reg() : 0;
    if ((opcode >= 0x50 && opcode < 0x58) || opcode == 0x68 || opcode == 0x6A ||
        (opcode == 0xFF && reg == 6)) {
      depth.known += 4;
    } else if (opcode >= 0x58 && opcode < 0x60) {
      depth.known -= 4;
      depth.isLost |= opcode == 0x58 + kEsp;
    } else if (isStackArithmetic(x, 0xEC)) {  // sub esp
      depth.known += x.immediate;
    } else if (isStackArithmetic(x, 0xC4)) {  // add esp
      depth.known -= x.immediate;
    } else if (opcode == 0x8B && x.modRm == 0xEC) {  // mov ebp, esp
      Depth now = depth;
      simplify(now);
      if (!now.isLost && now.calls.empty()) framePointer = now.known;
    } else if (opcode == 0x8B && x.modRm == 0xE5) {  // mov esp, ebp
      if (framePointer >= 0) depth = {.known = framePointer};
    } else if (opcode == 0x8D && reg == kEsp && isInMemory(x.modRm)) {
      if (x.rm() == kEbp && framePointer >= 0) {
        depth = {.known = framePointer - x.displacement};
      } else {
        depth.isLost = true;
      }
    } else if (opcode == 0xC9) {  // leave
      if (framePointer >= 0) depth = {.known = framePointer - 4};
    } else if (opcode == 0xB8) {
      eax = x.immediate;
    } else if (isCall(x.opcode)) {
      if (popped(x.target()) == Machine::kAllocates) {
        depth.known += eax;
      } else {
        depth.calls.push_back(x.target());
      }
    } else if (x.isIndirectCall()) {
      depth.calls.push_back(x.position);
    } else if (isRelative(x.opcode)) {
      jumpTo(x.target(), x.position);
    } else if (x.isIndirectJump()) {
      const std::uint32_t table = static_cast<std::uint32_t>(x.displacement) - base;
      const auto found = listing.tables.find(table);
      const std::uint32_t entries = found == listing.tables.end() ? 0 : found->second.size;
      for (std::uint32_t i = 0; i < entries; ++i) jumpTo(readLe32(image, table + 4 * i) - base, x.position);
    } else if (isReturn(x.opcode)) {
      equate(depth, Depth{});
    }
  }
}

}  // namespace silpack::ooffice
