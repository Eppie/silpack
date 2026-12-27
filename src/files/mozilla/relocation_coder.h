#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <unordered_map>
#include <vector>

#include "core/bytes.h"
#include "core/symbols/blended_symbol_model.h"
#include "core/symbols/symbol_coder.h"
#include "files/mozilla/guessed_number.h"
#include "files/mozilla/library.h"
#include "files/mozilla/link_order.h"

namespace silpack::mozilla {

// Codes the places that the loader has to adjust, together with the pointers that are there, in
// either direction. Almost all are in tables that the compiler made for C++ classes. They go best
// in the order in which the linker came across them.
class RelocationCoder {
 public:
  explicit RelocationCoder(SymbolCoder& coder);

  /// `relocations` must have the right size already. `constants` are the contents of .rconst.
  void code(std::vector<Relocation>& relocations, const Library& library, ByteView constants);

  /// Restore the exact input to the linker after coding the more regular guess.
  void codeOrder(std::vector<Relocation>& records, std::span<const std::uint32_t> positions);

 private:
  static constexpr std::size_t kSections = 32;
  static constexpr std::size_t kMatches = 3;

  // A relocation in a form that can be compared between libraries.
  struct Past {
    std::uint32_t gap = 0;       // since the previous place
    std::uint32_t target = 0;    // a section, or kNamed + the number of a name
    std::uint64_t distance = 0;  // from the place to where it points
  };
  static constexpr std::uint32_t kNamed = 32;

  struct Match {
    std::size_t minLength = 0;
    std::unordered_map<std::uint64_t, std::size_t> lastSeen;
    std::size_t position = 0;  // 0 for none
    std::size_t length = 0;
  };

  // The latest pointers into a section.
  struct Target {
    std::uint64_t last = 0;
    std::uint64_t beforeLast = 0;
    std::uint64_t distance = 0;                                   // from the place to where it points
    std::unordered_map<std::uint64_t, std::uint64_t> next;        // what came after a pointer
    std::unordered_map<std::uint64_t, std::uint64_t> nextAfter2;  // the same after two
  };

  void codePlace(Relocation& relocation);
  void codeSymbol(Relocation& relocation);
  void codeUnused(Relocation& relocation);
  void codeValue(Relocation& relocation);
  std::uint64_t codePointer(const Relocation& relocation, const Section& section);
  std::uint32_t codeUnit(BlendedSymbolModel& model, std::uint32_t value,
                         std::initializer_list<std::uint64_t> contexts,
                         std::array<std::optional<std::uint32_t>, kMatches> hints);
  void finish(const Relocation& relocation);

  const Past& past(std::size_t age) const { return history_[history_.size() - age]; }
  /// The string behind the one that starts at an address.
  std::optional<std::uint64_t> nextString(std::uint64_t address) const;

  void codePermutation(std::vector<Relocation>& records, const std::vector<Relocation>& ordered,
                       const std::vector<std::uint32_t>& ranks, std::span<const std::uint32_t> entries,
                       std::uint32_t first);
  BlendedSymbolModel orderModel_{{.bits = 8, .contexts = 12, .aspects = {16, 16, 33}, .tableBits = 15}};

  SymbolCoder& coder_;
  BlendedSymbolModel gaps_, sections_, kinds_, steps_;
  GuessedNumber places_{{.guesses = 1, .contexts = 1}};
  GuessedNumber symbols_{{.guesses = 6, .contexts = 3, .tableBits = 18}};
  GuessedNumber types_{{.guesses = 1, .contexts = 1}};
  GuessedNumber unused_{{.guesses = 4, .contexts = 2}};
  GuessedNumber values_{{.guesses = 3, .contexts = 3}};
  GuessedNumber pointers_{{.guesses = 7, .contexts = 5, .tableBits = 18}};

  // About the current library.
  const Library* library_ = nullptr;
  ByteView constants_;
  std::uint64_t constantsAddress_ = 0;
  std::unordered_map<std::uint32_t, std::uint32_t> symbolOf_;  // by name
  std::array<std::uint64_t, kSections> cursors_{};             // the last place in each section
  std::array<Target, kSections> targets_;
  std::uint32_t section_ = 0;
  std::uint32_t lastSymbol_ = 0;
  std::vector<std::uint32_t> unusedSoFar_;
  std::unordered_map<std::uint32_t, std::uint32_t> unusedNext_;

  // About all of them.
  std::vector<Past> history_;
  std::array<Match, kMatches> matches_;
  std::unordered_map<std::uint32_t, std::uint64_t> lastValue_;  // of a name, in any library
  std::array<std::uint64_t, 5> recent_{};                       // hashes of the last 0, 1, 2... relocations
  Past current_;
};

}  // namespace silpack::mozilla
