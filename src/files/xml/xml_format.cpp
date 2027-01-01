#include "files/all_formats.h"

#include <bit>
#include <stdexcept>

#include "core/coding/byte_stream.h"
#include "core/fail.h"
#include "core/input/tar.h"
#include "files/xml/member_order.h"
#include "files/xml/xml_model.h"

namespace silpack::xml {
namespace {

bool tryEncode(ByteView input, ArithmeticEncoder& encoder) {
  auto ordered = reorderMembers(input);
  if (!ordered) return false;
  compactPlayers(*ordered);
  const unsigned leaves = compactLeaves(*ordered);
  for (unsigned bit = 1; bit < (1u << kMemberFlags); bit <<= 1)
    encoder.encode((leaves & bit) != 0, BitProbability32{1} << 31);
  const auto blocks = (input.size() - ordered->size()) / kTarBlock;
  for (auto mask = std::bit_floor(input.size() / kTarBlock); mask; mask >>= 1)
    encoder.encode((blocks & mask) != 0, BitProbability32{1} << 31);
  encodeBytes(*ordered, encoder, makeModel<XmlModel>);
  return true;
}

Bytes decode(ArithmeticDecoder& decoder, std::size_t size) {
  decoder.checkedSize(size);
  unsigned leaves = 0;
  for (unsigned bit = 1; bit < (1u << kMemberFlags); bit <<= 1)
    if (decoder.decode(BitProbability32{1} << 31)) leaves |= bit;
  std::size_t blocks = 0;
  for (auto mask = std::bit_floor(size / kTarBlock); mask; mask >>= 1)
    if (decoder.decode(BitProbability32{1} << 31)) blocks |= mask;
  if (blocks > size / kTarBlock) fail("invalid XML archive length");
  Bytes ordered = decodeBytes(decoder, size - blocks * kTarBlock, makeModel<XmlModel>);
  expandLeaves(ordered, leaves, size);
  expandPlayers(ordered, (size - ordered.size()) / kTarBlock);
  return restoreMemberOrder(ordered);
}

}  // namespace

// The Silesia file `xml`: a tar of 21 XML files.
const FileFormat kFormat{tryEncode, decode};

}  // namespace silpack::xml
