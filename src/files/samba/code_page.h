#pragma once

#include <cstdint>
#include <string_view>
#include <vector>

#include "core/bytes.h"
#include "files/samba/character_names.h"

namespace silpack::samba {

// A file with a code page. It is mostly a list of characters, with the name of each one:
//
//   0xB090	0x76AD	#CJK UNIFIED IDEOGRAPH
//   0xB091	0x76AF	#CJK UNIFIED IDEOGRAPH
//
// All such lines are the same, except for the numbers and the names. Those that are written
// the same way as the last one before that was kept are taken out of the text.
struct CodePage {
  struct Entry {
    std::uint16_t code = 0;
    std::uint16_t character = 0;
  };
  // Some lines in a row that were taken out.
  struct Run {
    Entry before;  // the last one that was kept
    std::vector<Entry> entries;
  };

  Bytes text;  // the rest of the file, with a line for each run
  std::vector<Run> runs;
};

CodePage takeApart(ByteView file, const CharacterNames& names);
Bytes putTogether(const CodePage& page, const CharacterNames& names);

/// Finds the runs that the text mentions. What is in them is not known from it.
void findRuns(CodePage& page);

}  // namespace silpack::samba
