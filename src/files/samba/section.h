#pragma once

#include <cstddef>
#include <string_view>

namespace silpack::samba {

// What kind of text a file is, which decides how to model it.
enum class TextKind {
  kCode,      // C, and other source code
  kScript,    // programs for the shell, and settings
  kPlain,     // plain text
  kManual,    // manual pages, in troff
  kMarkup,    // HTML and SGML
  kTex,
  kPdfFrame,  // see Pdf
  kPdfPage,
};
inline constexpr std::size_t kTextKinds = 8;

TextKind textKindOf(std::string_view fileName);

// A piece of the text, such as a file.
struct Section {
  std::size_t end = 0;  // in the text
  TextKind kind = TextKind::kPlain;
};

}  // namespace silpack::samba
