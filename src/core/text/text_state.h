#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#include "core/input/history.h"
#include "core/input/letter_match.h"
#include "core/input/word_state.h"
#include "core/text/source_code_state.h"
#include "core/text/markup_state.h"
#include "core/text/pdf_page.h"
#include "core/text/section.h"
#include "core/text/token_match.h"

namespace silpack::text {

// Tracks tokens, markup and visible text across a sequence of files.
class TextState {
 public:
  // Matching across renamed identifiers is a property of the model for this stream.
  enum class IdentifierMatch { kDisabled, kEnabled };

  /// `history` must outlive this object.
  TextState(const History& history, std::vector<Section> sections, IdentifierMatch match);

  /// Takes in the byte that the history just took in.
  void next(std::uint8_t byte);

  const History& history() const { return history_; }
  const TokenMatch& tokenMatch() const { return tokenMatch_; }
  const SourceCodeState& code() const { return code_; }
  const MarkupState& markup() const { return markup_; }
  const WordState& words() const { return words_; }
  const LetterMatch& letters() const { return letters_; }
  const PdfPage& page() const { return page_; }

  /// Of the whole text, including what is still to come.
  std::size_t size() const { return sections_.empty() ? 0 : sections_.back().end; }
  /// The kind of text that the next byte belongs to.
  TextKind kind() const { return kind_; }
  /// Which section that is.
  std::size_t section() const { return section_; }
  /// How many lines of it came before.
  std::size_t linesBefore() const { return linesBefore_; }

 private:
  void enterSection();
  /// Whether the next byte is something that people would read.
  bool isText() const;
  void feedLetters(std::uint8_t byte, bool wasText);

  const History& history_;
  std::vector<Section> sections_;
  IdentifierMatch identifierMatch_;
  std::size_t section_ = 0;
  std::size_t sectionStart_ = 0;
  std::size_t linesBefore_ = 0;
  TextKind kind_ = TextKind::kPlain;

  TokenMatch tokenMatch_;
  SourceCodeState code_;
  MarkupState markup_;
  WordState words_;
  LetterMatch letters_{12, 5};
  PdfPage page_;

  std::size_t commandLeft_ = 0;  // of a command in TeX or troff: letters that are not text
  bool insideCommand_ = false;
};

}  // namespace silpack::text
