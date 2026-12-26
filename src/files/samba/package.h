#pragma once

#include <cstddef>
#include <optional>
#include <vector>

#include "core/bytes.h"
#include "files/samba/gif.h"
#include "files/samba/pdf.h"
#include "files/samba/section.h"

namespace silpack::samba {

// The Silesia file `samba` sorted out: a tar with the source code and manuals of Samba.
// Files that have something in common are next to each other, and whatever is itself
// compressed in there has been unpacked.
struct Package {
  Bytes headers;            // of all files, in the order of the tar
  Bytes text;               // the contents of most files, and the PDF files unpacked
  std::vector<Section> sections;  // of the text
  Bytes tables;             // the contents of files with tables of characters
  Bytes frames;             // of the GIF files
  std::vector<Pdf> pdfs;    // in the order in which they are in the text
  std::vector<Gif> gifs;
};

/// Returns nothing if `tar` is something else, or if packUp() would not give it back.
std::optional<Package> unpack(ByteView tar);
/// `size` is the size of the tar.
Bytes packUp(const Package& package, std::size_t size);

// To put a package together from its parts, start with the headers, the frames, and PDF
// files that have the right sizes.

/// Finds the sections of the text, and gives the text and the tables the right size.
void planText(Package& package);
/// Finds what the frames say about the pictures.
void readFrames(Package& package);
/// Fills in the PDF files from the text.
void readPdfs(Package& package);

}  // namespace silpack::samba
