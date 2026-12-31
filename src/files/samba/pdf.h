#pragma once

#include <cstddef>
#include <vector>

#include "core/bytes.h"

namespace silpack::samba {

struct PdfStream {
  int level = 0;  // for encodeZlibStream()
  Bytes content;
};

// A PDF file with its streams unpacked. The frame is what is left without them. It also
// lacks the lengths of the streams and the positions of the objects, which only repeat what
// can be seen from the file: there is an = where such a number was as expected.
struct Pdf {
  Bytes frame;
  std::vector<PdfStream> streams;
};

/// Streams that cannot be unpacked stay in the frame.
Pdf unpackPdf(ByteView file);
Bytes packPdf(const Pdf& pdf);

}  // namespace silpack::samba
