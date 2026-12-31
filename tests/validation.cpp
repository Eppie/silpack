#include "suite.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <string_view>

#include "core/array.h"
#include "core/codec.h"
#include "core/input/tar.h"
#include "core/little_endian.h"
#include "core/symbols/number_model.h"
#include "core/symbols/symbol_coder.h"
#include "files/all_formats.h"
#include "files/dickens/word_codes.h"
#include "files/mozilla/gif.h"
#include "files/mozilla/manifest_coder.h"
#include "files/mozilla/mozilla_package.h"
#include "files/ooffice/pe_image.h"
#include "files/osdb/test_table.h"
#include "files/reymont/pdf_layout_coder.h"
#include "files/samba/code_page_coder.h"
#include "files/samba/frame_coder.h"
#include "files/samba/header_list.h"
#include "files/samba/manual.h"
#include "files/samba/samba_package.h"
#include "files/sao/star.h"
#include "files/webster/markup_codes.h"
#include "files/xml/member_order.h"
#include "files/xml/tpc_data.h"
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
  mozilla::MozillaPackage package;
  auto& file = package.entries.emplace_back().file;
  file.name = "test";
  file.contents = {1, 2};
  const auto payload = encodeSymbols(
      [&](SymbolEncoder& encoder) { mozilla::ManifestCoder(encoder).code(package, 2 * kTarBlock); });
  const auto read = [&](std::size_t size, std::size_t limit) {
    ArithmeticDecoder arithmetic(payload, limit);
    SymbolDecoder decoder(arithmetic);
    mozilla::MozillaPackage output;
    mozilla::ManifestCoder(decoder).code(output, size);
    arithmetic.finish();
    return output.entries.size() == 1 && output.entries[0].file.contents.size() == 2;
  };
  return read(1024, 1024) && rejects([&] { read(512, 1024); }) && rejects([&] { read(1536, 1536); }) &&
         rejects([&] { read(1024, 1); });
}

bool playerProjection() {
  constexpr std::string_view names[] = {
      "elts.xml",     "pcc1.xml",   "pcc2.xml",   "pcc3.xml", "play1.xml", "play2.xml", "play3.xml",
      "sprot.xml",    "stats1.xml", "stats2.xml", "tal1.xml", "tal2.xml",  "tal3.xml",  "tpc.xml",
      "treebank.xml", "w3c1.xml",   "w3c2.xml",   "w3c3.xml", "w3c4.xml",  "w3c5.xml",  "weblog.xml"};
  Bytes tar;
  for (auto name : names) {
    std::string content;
    if (name == "stats2.xml") content = "<!ELEMENT PLAYER (NAME,RUNS?)>\n";
    for (int i = 0; i < 80; ++i) {
      if (name == "stats1.xml") content += "<PLAYER><RUNS>2</RUNS><NAME> A </NAME></PLAYER>";
      if (name == "stats2.xml") content += "<PLAYER><NAME>A</NAME><RUNS>2</RUNS></PLAYER>";
      if (name == "tal1.xml" || name == "tal2.xml") {
        content += "<unit/><Register></Register><Register></Register><Register></Register>";
      }
    }
    if (name == "tal2.xml") content += "<unrelated/>";
    if (name == "tpc.xml") {
      // Supply synthetic names for all categories in first-use order.
      std::string compact = "<TPC>\1";
      for (char c = 'a'; c <= 'r'; ++c) {
        compact += c;
        compact += '\n';
      }
      compact += "</TPC>";
      content = xml::rewriteOrders(compact, true, 512000);
      if (content.empty() || xml::rewriteOrders(content, false, content.size()) != compact ||
          !xml::rewriteOrders(compact, true, content.size() - 1).empty() ||
          !xml::rewriteOrders("<TPC>\1x", true, 512000).empty())
        return false;
      auto edited = content;
      const auto key = edited.find("<Key>");
      if (key == edited.npos || key + 5 >= edited.size()) return false;
      edited[key + 5] = '9';
      if (!xml::rewriteOrders(edited, false, edited.size()).empty()) return false;
    }
    Bytes header(kTarBlock);
    std::copy(name.begin(), name.end(), header.begin());
    auto size = content.size();
    for (int i = 134; i >= 124; --i) {
      header[static_cast<std::size_t>(i)] = static_cast<std::uint8_t>('0' + size % 8);
      size /= 8;
    }
    tar.insert(tar.end(), header.begin(), header.end());
    tar.insert(tar.end(), content.begin(), content.end());
    tar.resize((tar.size() + kTarBlock - 1) / kTarBlock * kTarBlock, 0x7f);
  }
  auto ordered = xml::reorderMembers(tar);
  if (!ordered) return false;
  const auto blocks = xml::compactPlayers(*ordered);
  if (!blocks || ordered->size() + blocks * kTarBlock != tar.size()) return false;
  auto bad = *ordered;
  if (!rejects([&] { xml::expandPlayers(bad, blocks + 1); })) return false;
  const auto before = *ordered;
  const unsigned mask = xml::compactLeaves(*ordered);
  if (mask != 25 || ordered->size() >= before.size()) return false;
  bad = *ordered;
  if (!rejects([&] { xml::expandLeaves(bad, mask, before.size() - 1); })) return false;
  xml::expandLeaves(*ordered, mask, before.size());
  if (*ordered != before) return false;
  xml::expandPlayers(*ordered, blocks);
  if (xml::restoreMemberOrder(*ordered) != tar) return false;
  // A player's name that differs between layouts must retain its literal spelling.
  constexpr std::string_view item = ">A</NAME>";
  const auto pos = std::ranges::search(*ordered, item);
  if (pos.empty()) return false;
  pos.begin()[1] = 'Z';
  const auto changed = *ordered;
  return xml::compactPlayers(*ordered) == 0 && changed == *ordered;
}

bool byteViews() {
  const Bytes bytes{0, 'a', 0xFF, 0};
  const auto text = asText(bytes);
  if (text.size() != bytes.size() || text.data() != reinterpret_cast<const char*>(bytes.data())) return false;
  Bytes copy;
  appendText(copy, text);
  return copy == bytes && asText({}).empty();
}

bool littleEndianFields() {
  const Bytes bytes{0, 0x78, 0x9A, 0xBC, 0xDE, 0x12, 0x34, 0x56, 0xF8};
  Bytes copy(bytes.size(), 0);
  writeLittleEndian(copy, 1, 8, 0xF8563412DEBC9A78ULL);
  if (copy != bytes) return false;
  writeLe32(copy, 2, 0xAABBCCDDu);
  if (copy != Bytes{0, 0x78, 0xDD, 0xCC, 0xBB, 0xAA, 0x34, 0x56, 0xF8}) return false;
  return readLe16(bytes, 1) == 0x9A78u && readLe32(bytes, 1) == 0xDEBC9A78u &&
         readLittleEndian(bytes, 1, 3) == 0xBC9A78u && readLittleEndian(bytes, 1, 8) == 0xF8563412DEBC9A78ULL;
}

bool tarFields() {
  Bytes header(kTarBlock, 'x');
  if (tarNameField(header) != std::string(100, 'x')) return false;
  header[1] = '/';
  header[3] = 0;
  if (tarNameField(header) != "x/x" || tarMemberName(header) != "x") return false;
  header[2] = 0;
  if (tarNameField(header) != "x/" || !tarMemberName(header).empty()) return false;

  header.assign(kTarBlock + 1, 0xFF);
  Bytes expected = header;
  std::fill_n(expected.begin() + 148, 8, ' ');
  return prepareTarChecksum(header) == 504 * 255 + 8 * 32 && header == expected;
}

bool tarHeaderStyles() {
  // Both archives contain a one-byte file called x/a, with mode and time zero.
  samba::HeaderList list;
  list.names = {'x', '/', 'a', '\n'};
  list.numbers.push_back({.size = 1});
  const Bytes headers = samba::joinHeaders(list);
  if (headers.size() != kTarBlock ||
      !std::ranges::equal(ByteView(headers).subspan(148, 8), std::string_view("003651\0 ", 8)) ||
      samba::joinHeaders(samba::splitHeaders(headers)) != headers)
    return false;

  mozilla::MozillaPackage package;
  auto& file = package.entries.emplace_back().file;
  file.name = "x/a";
  file.contents = {'b'};
  const Bytes tar = mozilla::pack(package);
  if (tar.size() != 2 * kTarBlock ||
      !std::ranges::equal(ByteView(tar).subspan(148, 8), std::string_view("  7273\0 ", 8)))
    return false;
  const auto copy = mozilla::unpack(tar);
  return copy && mozilla::pack(*copy) == tar;
}

bool tarMembers() {
  samba::HeaderList list;
  list.first.resize(kTarBlock);
  list.names = {'a', '\n'};
  list.numbers.push_back({.size = 1});
  samba::SambaPackage package;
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

bool literalPageMarker() {
  const samba::CharacterNames names("");
  constexpr std::string_view text =
      "0x41 0x4E00 #CJK UNIFIED IDEOGRAPH\n0x42 0x4E01 #CJK UNIFIED IDEOGRAPH\n\1\n";
  const Bytes input(text.begin(), text.end());
  auto page = samba::takeApart(input, names);
  samba::CodePage copy;
  copy.text = page.text;
  samba::findRuns(copy);
  if (page.runs.size() != 2 || page.runs.size() != copy.runs.size()) return false;
  const auto stream =
      encodeSymbols([&](SymbolEncoder& writer) { samba::CodePageCoder(writer, names).code(page); });
  decodeSymbols(stream, [&](SymbolDecoder& reader) { samba::CodePageCoder(reader, names).code(copy); });
  return samba::putTogether(copy, names) == input;
}

bool syllablePages() {
  const samba::CharacterNames names("");
  samba::CodePage page;
  auto& first = page.runs.emplace_back().entries;
  // A complete syllable alphabet split into two interleaved ordered sets.
  constexpr unsigned count = 19 * 21 * 28;
  for (unsigned i = 0, code = 0x8141; i < count; ++i) {
    if (i % 5 == 0) continue;
    while (code >= 0xa100 && (code & 255) > 0xa0) ++code;
    first.push_back({static_cast<std::uint16_t>(code++), static_cast<std::uint16_t>(0xac00 + i)});
  }
  for (unsigned i = 0, code = 0xb0a1; i < count; i += 5) {
    while ((code & 255) < 0xa1 || (code & 255) == 0xff) ++code;
    first.push_back({static_cast<std::uint16_t>(code++), static_cast<std::uint16_t>(0xac00 + i)});
  }
  // The next long run has no such partition and must fall back.
  page.runs.emplace_back().entries.resize(count, {42, 42});
  const auto original = page;
  const auto stream =
      encodeSymbols([&](SymbolEncoder& writer) { samba::CodePageCoder(writer, names).code(page); });
  samba::CodePage copy;
  copy.runs.resize(original.runs.size());
  decodeSymbols(stream, [&](SymbolDecoder& reader) { samba::CodePageCoder(reader, names).code(copy); });
  for (std::size_t i = 0; i < original.runs.size(); ++i)
    if (!std::ranges::equal(original.runs[i].entries, copy.runs[i].entries,
                            [](auto a, auto b) { return a.character == b.character && a.code == b.code; }))
      return false;
  return true;
}

bool manualEdits() {
  constexpr auto path = "/docs/manpages/demo.1";
  const std::string donor = ".TH \"FIRST\" \"1\" \"date\"\n";
  const std::string text =
      "<refentrytitle>demo</refentrytitle><manvolnum>1</manvolnum>"
      "<refname>demo</refname><refpurpose>tool</refpurpose></refnamediv>"
      "<para>Some words in the source.</para>";
  const std::string original =
      ".TH \"DEMO\" \"1\" \"date\"\n.SH NAME\ndemo \\- tool\n.PP\nSome words in the target.\n";
  const Bytes bytes(original.begin(), original.end());
  auto init = [&]() {
    samba::Manuals manuals;
    manuals.page("/docs/manpages/first.1", Bytes(donor.begin(), donor.end()), donor.size(), false);
    manuals.read("/docs/docbook/manpages/demo.1.sgml", text);
    return manuals;
  };
  auto script = init().page(path, bytes, bytes.size(), false);
  if (script.empty() || script.size() >= bytes.size() ||
      init().page(path, script, bytes.size(), true) != bytes)
    return false;
  script.pop_back();
  return rejects([&]() { init().page(path, script, bytes.size(), true); });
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
             silpack::Array<reymont::TextBlock> blocks;
             const std::string text = "a\n";
             reymont::PdfLayoutCoder(decoder, text).code(blocks);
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
  suite.check(playerProjection(), "XML player records, empty elements, padding, length and literal fallback");
  suite.check(byteViews(), "byte views preserve embedded NULs and high bytes");
  suite.check(littleEndianFields(), "unaligned unsigned little-endian fields");
  suite.check(tarFields(), "tar name boundaries and unsigned header checksum");
  suite.check(tarHeaderStyles(), "Samba and Mozilla tar checksum padding and reconstruction");
  suite.check(tarMembers(), "Samba and XML tar members, names and content sizes");
  suite.check(literalPageMarker(), "Samba literal run marker after an extracted code page entry");
  suite.check(syllablePages(), "Samba sorted syllable sets and literal fallback");
  suite.check(manualEdits(), "Samba man page regeneration and truncated edits");
  suite.check(imageFrames(), "truncated Mozilla and Samba image frames");
  suite.check(formatLengths(), "invalid headers, record lengths and address deltas");
  suite.check(textLayout(), "Reymont block count and truncated Webster markup");
  suite.check(wordCodes(), "invalid Dickens references, escapes and expansion");
  suite.check(literalStreams(), "embedded stream length and remaining input");
}

}  // namespace tests
