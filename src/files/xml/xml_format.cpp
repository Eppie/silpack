#include "files/all_formats.h"

#include "core/coding/byte_stream.h"
#include "files/xml/member_order.h"
#include "files/xml/xml_model.h"

namespace silpack::xml {
namespace {

bool tryEncode(ByteView input, ArithmeticEncoder& encoder) {
  const auto ordered = reorderMembers(input);
  if (!ordered) return false;
  encodeBytes(*ordered, encoder, makeModel<XmlModel>);
  return true;
}

Bytes decode(ArithmeticDecoder& decoder, std::size_t size) {
  return restoreMemberOrder(decodeBytes(decoder, size, makeModel<XmlModel>));
}

}  // namespace

// The Silesia file `xml`: a tar of 21 XML files.
const FileFormat kFormat{tryEncode, decode};

}  // namespace silpack::xml
