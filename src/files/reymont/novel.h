#pragma once

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace silpack::reymont {

// Lines of the novel that follow each other on a page.
struct TextBlock {
  struct Line {
    std::size_t begin = 0, end = 0;  // in Novel::text
    bool isHyphenated = false;       // the line ends inside a word
    std::vector<int> skips;          // as in TextLine
  };
  std::vector<Line> lines;
  bool isIndented = false;  // the first line. After that, all lines are that start a paragraph
  // How far TeX's position of the first line was ahead of that in the PDF file, in scaled points.
  int leadX = 0;
  int leadY = 0;
};

// The PDF file, taken apart.
struct Novel {
  /// The text without line breaks: one paragraph after another, each ending with a line feed. The
  /// characters are numbered as in TeX's Polish fonts.
  std::string text;
  std::vector<TextBlock> blocks;
  /// The file without the blocks, and without numbers that follow from the rest.
  std::string frame;
};

/// Returns nothing if packUp() would not restore the file.
std::optional<Novel> unpack(std::string_view file);
std::string packUp(const Novel& novel);

}  // namespace silpack::reymont
