#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#include "core/file_model.h"
#include "core/input/english_words.h"
#include "core/input/letter_match.h"
#include "files/xml/xml_document.h"

namespace silpack::xml {

// What the shared model gets to know about `xml`.
class XmlModel final : public FileModel {
 public:
  explicit XmlModel(const History& history) : FileModel(history), document_(history) {}

  int tableBits() const override { return 19; }
  std::size_t tableWays() const override { return 4; }
  LearningRates learningRates() const override {
    return {.first = 0.0015f,
            .firstLate = 0.00035f,
            .firstHalfway = 1500000.0f,
            .second = 0.002f,
            .firstSetLate = 0.35f,
            .firstSetHalfway = 100000.0f,
            .refiner = 0.012f};
  }

  void next(std::uint8_t byte) override;
  std::vector<Context> refinerContexts() const override;

  std::vector<Context> contexts() const override;
  std::vector<Aspect> aspects() const override;
  std::vector<Aspect> mainAspects() const override;

  std::uint64_t currentUnit() const override;
  const Bytes* plainText() const override { return &document_.words().plainText(); }
  bool insidePlainText() const override { return insideText(); }

 private:
  bool insideText() const { return document_.part() == XmlDocument::Part::kText; }
  std::size_t part() const { return static_cast<std::size_t>(document_.part()); }
  std::size_t fileKind() const { return static_cast<std::size_t>(document_.tar().fileKind()); }
  std::size_t elementClass() const;
  std::size_t placeInUnit() const;

  // Only the prose, including the brackets at each end of a stretch of text.
  // The next letter often comes from a different edition of the same document.
  void readText(std::uint8_t byte);

  XmlDocument document_;
  EnglishWords forms_;
  LetterMatch match_{12, 5};
};

}  // namespace silpack::xml
