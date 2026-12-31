#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "core/symbols/number_model.h"
#include "core/symbols/symbol_coder.h"
#include "core/symbols/symbol_model.h"
#include "files/reymont/novel.h"
#include "files/reymont/typesetting.h"

namespace silpack::reymont {

// Codes how the text is laid out on the pages, when the text itself is known: how many lines there
// are on each page, and where they end. The skips between the letters follow from that, and only
// exceptions are coded.
class PdfLayoutCoder {
 public:
  /// `text` must outlive this object.
  PdfLayoutCoder(SymbolCoder& coder, const std::string& text) : coder_(coder), text_(text) {}

  void code(std::vector<TextBlock>& blocks);

 private:
  void codeBlock(TextBlock& block);
  // A place where a line may end.
  struct Candidate {
    std::size_t end = 0;
    bool isHyphen = false;  // it would split a word
    double stretch = 0.0;   // how far the spaces would have to stretch
  };
  std::vector<Candidate> findEnds(std::size_t begin, Length width) const;
  /// Codes where a line ends that starts at line.begin.
  void codeEnd(TextBlock::Line& line, Length width);
  /// Codes whether this is where the line ends. `nextStretch` is that of the next space.
  bool codeIsEnd(const Candidate& candidate, double nextStretch, bool isActual);
  void codeSkips(TextBlock::Line& line, Length width, Length lead);

  bool isParagraphEnd(std::size_t position) const {
    return position >= text_.size() || text_[position] == '\n';
  }
  std::uint8_t letterAt(std::size_t position) const {
    return position < text_.size() ? static_cast<std::uint8_t>(text_[position]) : std::uint8_t{0};
  }

  // The kerning between two letters is learned as they occur.
  struct Kern {
    int steps = 0;
    bool isKnown = false;
  };
  Kern& kernOf(std::uint8_t first, std::uint8_t second) { return kerns_[std::size_t{first} << 8 | second]; }
  const Kern& kernOf(std::uint8_t first, std::uint8_t second) const {
    return kerns_[std::size_t{first} << 8 | second];
  }

  SymbolCoder& coder_;
  const std::string& text_;
  std::vector<Kern> kerns_ = std::vector<Kern>(1 << 16);

  std::vector<TextBlock> lastBlocks_ = std::vector<TextBlock>(2);  // latest first, without the lines
  std::size_t lastLineCount_ = 0;
  double lastStretch_ = 0.0;
  bool wasHyphenated_ = false;

  NumberModel numbers_;
  SymbolModel ends_{{.bits = 1, .contexts = 5, .guides = 2}};
  SymbolModel flags_{{.bits = 1, .contexts = 2}};  // for questions that rarely have a surprising answer
  NumberModel skips_;
};

}  // namespace silpack::reymont
