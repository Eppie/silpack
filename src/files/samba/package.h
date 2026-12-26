#pragma once

#include <cstddef>
#include <optional>
#include <vector>

#include "core/bytes.h"
#include "files/samba/gif.h"
#include "files/samba/pdf.h"

namespace silpack::samba {

// The Silesia file `samba` sorted out: a tar with the source code and manuals of Samba.
// Whatever is itself compressed in there has been unpacked and is kept apart. The rest is
// one long text: first the headers of all files, then their contents.
struct Package {
  std::size_t files = 0;
  Bytes text;
  std::vector<Pdf> pdfs;  // in the order in which they are in the text, with their streams
  std::vector<Gif> gifs;  // the same, but their pixels are not in the text
};

/// Returns nothing if `tar` is something else, or if packUp() would not give it back.
std::optional<Package> unpack(ByteView tar);
/// `size` is the size of the tar.
Bytes packUp(const Package& package, std::size_t size);

/// Cuts the text into its parts, and fills in all that they say about the rest. The number
/// of files and the sizes of what belongs to PDF files must be there already.
void readText(Package& package);

}  // namespace silpack::samba
