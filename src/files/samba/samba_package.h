#pragma once

#include <cstddef>
#include <optional>

#include "core/array.h"
#include "core/bytes.h"
#include "core/text/section.h"
#include "files/samba/character_names.h"
#include "files/samba/code_page.h"
#include "files/samba/pdf.h"
#include "files/samba/samba_gif.h"

namespace silpack::samba {

// The Silesia file `samba` sorted out: a tar with the source code and manuals of Samba.
// Files that have something in common are next to each other, and whatever is itself
// compressed in there has been unpacked.
struct SambaPackage {
  Bytes headers;                      // of all files, in the order of the tar
  Bytes text;                         // the contents of most files, and the PDF files unpacked
  Array<std::size_t> rewrittenSizes;  // after condensing generated headers and scripts
  Array<text::Section> sections;      // of the text
  Array<Pdf> pdfs;                    // in the order in which they are in the text
  Array<CodePage> tables;             // files with tables of characters; the first one has their names
  Array<SambaGif> gifs;
};

/// Returns nothing if `tar` is something else, or if packUp() would not give it back.
std::optional<SambaPackage> unpack(ByteView tar);
/// `size` is the size of the tar.
Bytes packUp(const SambaPackage& package, std::size_t size);

/// The names of all characters, for the code pages.
CharacterNames namesFor(const SambaPackage& package);

// To put a package together from its parts, start with the headers, and PDF files that have
// the right sizes.

/// Finds the sections of the text, and gives the text and the lists the right size.
void planText(SambaPackage& package, std::size_t tarSize, std::size_t maxExpandedBytes);
/// Fills in the PDF files from the text.
void readPdfs(SambaPackage& package);

}  // namespace silpack::samba
