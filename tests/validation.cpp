#include "suite.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <vector>

#include "core/codec.h"
#include "core/input/tar.h"
#include "core/symbols/number_model.h"
#include "core/symbols/symbol_coder.h"
#include "files/all_formats.h"
#include "files/dickens/word_codes.h"
#include "files/mozilla/gif.h"
#include "files/mozilla/manifest_coder.h"
#include "files/ooffice/pe_image.h"
#include "files/osdb/test_table.h"
#include "files/reymont/layout_coder.h"
#include "files/samba/frame_coder.h"
#include "files/samba/header_list.h"
#include "files/samba/package.h"
#include "files/sao/star.h"
#include "files/webster/markup_codes.h"
#include "files/xml/member_order.h"
#include "symbols.h"

namespace tests {
namespace {

using namespace silpack;

template <typename Action>
bool rejects(Action action) {
  try {
    action();
  } catch (const std::runtime_error&) {
    return true;
  }
  return false;
}

// Use a tiny format whose output is independent of the declared size.
// This exercises framing without allocating a statistical model.
bool archiveFraming() {
  const std::array formats = {FileFormat{[](ByteView, ArithmeticEncoder&) { return true; },
                                         [](ArithmeticDecoder&, std::size_t) { return Bytes{42}; }}};
  const Bytes input{42};
  const Bytes archive = compress(input, formats);
  if (archive != Bytes{17, 1} || decompress(archive, formats, 1) != input) return false;
  if (!rejects([&] { decompress(archive, formats, 0); })) return false;
  const Bytes invalid[] = {{},         {0x80},  {0x91, 0, 1},
                           {17},       {17, 0}, {17, 2},
                           {17, 1, 1}, {33, 1}, {0x91, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 2, 1}};
  for (const auto& bytes : invalid)
    if (!rejects([&] { decompress(bytes, formats); })) return false;
  return true;
}

bool arithmeticFraming() {
  // Exercise every register fill length, including streams shorter than eight bytes.
  for (std::size_t bits = 0; bits <= 128; ++bits) {
    Bytes bytes;
    ArithmeticEncoder encoder(bytes);
    for (std::size_t i = 0; i < bits; ++i) encoder.encode(i % 3 == 0, 0x55555555u);
    encoder.finish();
    ArithmeticDecoder decoder(bytes);
    for (std::size_t i = 0; i < bits; ++i)
      if (decoder.decode(0x55555555u) != (i % 3 == 0)) return false;
    decoder.finish();
    // Read past the last legal lookahead bit even if the input ended in
    // a sequence of symbols with very high probability.
    if (!rejects([&] {
          for (int i = 0; i < 64; ++i) decoder.decode(1u << 31);
        }))
      return false;
  }
  return true;
}

bool literalStreams() {
  const Bytes input(27, 0xA5);
  const auto bytes = encodeSymbols([&](SymbolEncoder& encoder) { encoder.writeStream(input); });
  ArithmeticDecoder decoder(bytes);
  if (SymbolDecoder(decoder).readStream() != input) return false;
  decoder.finish();
  const auto forged = encodeSymbols([](SymbolEncoder& encoder) { encoder.codeEvenly(999999, 32); });
  return rejects([&] { decodeSymbols(forged, [](SymbolDecoder& in) { return in.readStream(); }); }) &&
         rejects([&] {
           ArithmeticDecoder limited(bytes, input.size() - 1);
           SymbolDecoder(limited).readStream();
         });
}

bool manifestSizes() {
  mozilla::Package package;
  auto& file = package.entries.emplace_back().file;
  file.name = "test";
  file.contents = {1, 2};
  const auto payload = encodeSymbols(
      [&](SymbolEncoder& encoder) { mozilla::ManifestCoder(encoder).code(package, 2 * kTarBlock); });
  const auto read = [&](std::size_t size, std::size_t limit) {
    ArithmeticDecoder arithmetic(payload, limit);
    SymbolDecoder decoder(arithmetic);
    mozilla::Package output;
    mozilla::ManifestCoder(decoder).code(output, size);
    arithmetic.finish();
    return output.entries.size() == 1 && output.entries[0].file.contents.size() == 2;
  };
  return read(1024, 1024) && rejects([&] { read(512, 1024); }) && rejects([&] { read(1536, 1536); }) &&
         rejects([&] { read(1024, 1); });
}

bool tarMembers() {
  samba::HeaderList list;
  list.first.resize(kTarBlock);
  list.names = {'a', '\n'};
  list.numbers.push_back({.size = 1});
  samba::Package package;
  package.headers = samba::joinHeaders(list);
  samba::planText(package, 2 * kTarBlock, 1);
  if (package.text.size() != 1 || xml::reorderMembers(package.headers)) return false;
  if (!rejects([&] { xml::restoreMemberOrder(package.headers); }) ||
      !rejects([&] { samba::planText(package, kTarBlock, 1); }) ||
      !rejects([&] { samba::planText(package, 2 * kTarBlock, 0); }))
    return false;
  list.names = {'<', 'a', '\n'};
  if (!rejects([&] { samba::joinHeaders(list); })) return false;
  list.names = {'a'};
  return rejects([&] { samba::joinHeaders(list); });
}

bool imageFrames() {
  const Bytes input{'G', 'I', 'F', '8'};
  ByteView outlines = input;
  if (!rejects([&] { mozilla::readOutline(outlines); })) return false;
  for (int length : {-1, 13, 14, 1025}) {
    const auto payload = encodeSymbols([=](SymbolEncoder& encoder) { NumberModel().code(encoder, length); });
    if (!rejects([&] {
          ArithmeticDecoder arithmetic(payload, 1024);
          SymbolDecoder decoder(arithmetic);
          Bytes frame;
          samba::FrameCoder(decoder).code(frame);
        }))
      return false;
  }
  return true;
}

bool formatLengths() {
  const auto invalid = [](const FileFormat& format, std::size_t size, ByteView payload) {
    return rejects([&] {
      ArithmeticDecoder decoder(payload);
      format.decode(decoder, size);
    });
  };
  const auto header = encodeSymbols([](SymbolEncoder& encoder) { encoder.codeEvenly(1024, 20); });
  const auto text = encodeSymbols([](SymbolEncoder& encoder) { encoder.codeEvenly(3, 32); });
  const auto address = encodeSymbols([](SymbolEncoder& encoder) {
    for (std::size_t i = 0; i < osdb::kColumns; ++i) encoder.codeEvenly(1, 31);
    NumberModel().code(encoder, -1);
  });
  for (int length : {0, 2}) {
    const auto payload = encodeSymbols([=](SymbolEncoder& encoder) {
      SymbolModel molecule({.bits = 1, .contexts = 1});
      encoder.code(molecule, 0, {0});
      NumberModel().code(encoder, length);
    });
    if (!invalid(nci::kFormat, 1, payload)) return false;
  }
  if (sao::readStar(Bytes(sao::kStarSize - 1))) return false;
  if constexpr (sizeof(std::size_t) > 4)
    if (ooffice::PeImage::validFileSize(std::uint64_t{1} << 32)) return false;
  return invalid(mr::kFormat, 512, header) && invalid(sao::kFormat, 57, header) &&
         invalid(ooffice::kFormat, 4095, header) && invalid(xray::kFormat, 239, header) &&
         invalid(webster::kFormat, 1, text) && invalid(osdb::kFormat, 1, address);
}

bool textLayout() {
  const auto payload = encodeSymbols([](SymbolEncoder& encoder) { encoder.codeEvenly(42, 32); });
  return rejects([&] {
           decodeSymbols(payload, [](SymbolDecoder& decoder) {
             std::vector<reymont::TextBlock> blocks;
             const std::string text = "a\n";
             reymont::LayoutCoder(decoder, text).code(blocks);
           });
         }) &&
         rejects([] { webster::expandMarkup(Bytes{2}); });
}

bool wordCodes() {
  const Bytes malformed[] = {{2},          {2, 'x'},          {1},          {1, 1}, {1, 'a'},    {0x80},
                             {0x80, 0xc0}, {0x80, 0xc0, ' '}, {0x80, 0x80}, {0xc0}, {0xbf, 0x80}};
  for (const auto& bytes : malformed)
    if (!rejects([&] { dickens::decodeWords(bytes, 16); })) return false;
  const Bytes repeated{0xc0, 'a', 'b', ' ', 0xc0};
  return dickens::decodeWords(repeated, 5) == Bytes{'a', 'b', ' ', 'a', 'b'} &&
         rejects([&] { dickens::decodeWords(repeated, 4); });
}

}  // namespace

void testValidation(Suite& suite) {
  suite.check(archiveFraming(), "archive size, output limit and canonical headers");
  suite.check(arithmeticFraming(), "arithmetic terminator and bounded lookahead");
  suite.check(manifestSizes(), "Mozilla manifest sizes and expansion limit");
  suite.check(tarMembers(), "Samba and XML tar members, names and content sizes");
  suite.check(imageFrames(), "truncated Mozilla and Samba image frames");
  suite.check(formatLengths(), "invalid headers, record lengths and address deltas");
  suite.check(textLayout(), "Reymont block count and truncated Webster markup");
  suite.check(wordCodes(), "invalid Dickens references, escapes and expansion");
  suite.check(literalStreams(), "embedded stream length and remaining input");
}

}  // namespace tests
