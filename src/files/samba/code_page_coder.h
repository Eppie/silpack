#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

#include "core/symbols/number_model.h"
#include "core/symbols/symbol_coder.h"
#include "files/samba/character_names.h"
#include "files/samba/code_page.h"

namespace silpack::samba {

// Codes which characters are in code pages, in either direction.
//
// Each character has one place in a code page, so only those that have not been used yet are
// possible. All of these get a score, and the higher the score, the more likely they are.
// It depends on questions such as: how far is it from the last character? Are the
// characters next to it in use already? Is it close to the last one in other code pages?
// Chinese characters, for example, may be sorted by how they are pronounced, or by how
// many strokes it takes to write them.
class CodePageCoder {
 public:
  CodePageCoder(SymbolCoder& coder, const CharacterNames& names);

  /// The page must have its text, and all runs that the text mentions.
  void code(CodePage& page);

 private:
  using Entry = CodePage::Entry;

  static constexpr std::size_t kCharacters = std::size_t{1} << 16;
  static constexpr std::size_t kQuestions = 11;
  static constexpr std::size_t kAnswers = 1024;  // to each question
  using Answers = std::array<std::uint16_t, kQuestions>;

  // The characters come in blocks, and each block has its own list of unused ones.
  enum Block { kIdeographs, kSyllables, kPrivate, kCompatible, kOther, kBlocks };
  static Block blockOf(std::size_t character);
  // Or a character may not need its score.
  enum Kind { kSameFollower = kBlocks, kUsed, kSameAsCode };

  void startPage();
  void finishPage();
  void codeStep(Entry& entry);
  void codeEntry(Entry& entry);
  void add(Entry entry);
  std::uint16_t codeUnused(std::uint16_t code, std::uint16_t character, Block block);
  Answers answersFor(std::size_t character, std::size_t rank, std::size_t code) const;
  void learn(std::size_t chosen);

  SymbolCoder& coder_;
  NumberModel numbers_;
  SymbolModel kind_{{.bits = 3, .contexts = 3, .tableBits = 12}};
  std::array<std::uint64_t, 2> lastKinds_{};

  std::vector<std::vector<std::uint16_t>> allCharacters_;  // by block

  // About this code page.
  std::vector<Entry> entries_;
  std::vector<std::vector<std::uint16_t>> unused_;  // by block
  std::vector<int> placeOf_;                        // of each character, or -1
  int lastJump_ = 0;                                // over how many unused ones, on the scale of levelOf()
  std::size_t nextRank_ = 0;                        // of the first unused character after the last one

  // About earlier ones.
  std::vector<std::uint8_t> pagesWith_;                  // for each character
  std::vector<std::vector<int>> placesInBigPages_;       // the latest is last
  std::vector<std::uint8_t> parts_;                      // for each character: in which part of each big page
  std::vector<std::vector<std::uint16_t>> smallPages_;   // the character for each code

  // The score is the sum of what each answer is worth.
  std::vector<float> worth_;
  std::vector<float> experience_;
  std::vector<float> change_;
  std::vector<Answers> answers_;  // for each candidate
  std::vector<double> sums_;
};

}  // namespace silpack::samba
