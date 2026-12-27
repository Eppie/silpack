#pragma once

#include <cstdint>
#include <vector>

#include "core/file_model.h"
#include "core/input/word_state.h"
#include "files/dickens/english_state.h"

namespace silpack::dickens {

// What the shared model gets to know about English text whose words encodeWords() coded.
class EnglishModel final : public FileModel {
 public:
  explicit EnglishModel(const History& history);

  void next(std::uint8_t byte) override;

  int tableBits() const override { return 22; }
  float mixerRateScale() const override { return 0.4f; }
  std::vector<Context> contexts() const override;
  std::vector<Aspect> aspects() const override;
  std::vector<Aspect> mainAspects() const override;
  std::uint64_t currentUnit() const override { return words_.current(); }

 private:
  /// What is going on, on a scale from 0 to kSituations - 1: how far into a word we are, and
  /// what kind of byte came last.
  std::size_t situation() const;
  static constexpr std::size_t kSituations = 8 * 5;

  WordState words_;
  EnglishState english_;
};

}  // namespace silpack::dickens
