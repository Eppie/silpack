#include "suite.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

#include "core/hash.h"
#include "core/input/history.h"
#include "core/input/tar.h"
#include "core/model/stretch_squash.h"
#include "core/text/pdf_page.h"
#include "core/text/source_code_state.h"
#include "core/text/sparse_bit_correction.h"
#include "core/text/text_state.h"
#include "core/text/token_correction.h"
#include "core/text/token_match.h"
#include "files/dickens/book_style.h"
#include "files/dickens/word_classes.h"
#include "files/dickens/word_codes.h"
#include "files/mozilla/mozilla_text_model.h"
#include "files/samba/header_list.h"
#include "files/samba/samba_package.h"
#include "files/samba/scope_forecast.h"
#include "files/samba/word_memory.h"
#include "files/webster/common_words.h"
#include "symbols.h"

namespace tests {
namespace {

using silpack::Bytes;
namespace text = silpack::text;

bool sparseBitCorrection() {
  constexpr silpack::BitProbability32 half = 1u << 31;
  constexpr float rate = .012f;
  text::SparseBitCorrection<2> prefix(1), worker(1);

  // Two features collide. The second gradient sees the first one's squared error.
  if (!prefix.begin(half)) return false;
  prefix.add(0, 1.f);
  prefix.add(0, -.5f);
  if (prefix.predict() != half) return false;
  prefix.learn(1, rate);
  float weight = rate * .5f / std::sqrt(1.25f);
  weight += rate * -.25f / std::sqrt(1.3125f);
  const auto expected = static_cast<silpack::BitProbability32>(silpack::squash(weight) * 4294967296.);
  const auto probe = [&](auto& model) {
    if (!model.begin(half)) return silpack::BitProbability32{0};
    model.add(0, 1.f);
    return model.predict();
  };

  // A new worker inherits both weight and accumulated error, with no pending terms.
  worker.copyWeightsFrom(prefix);
  worker.learn(0, rate);
  if (probe(worker) != expected) return false;

  // Neither a disabled correction nor an extreme probability trains stale terms.
  if (prefix.begin(half, false)) return false;
  prefix.learn(0, rate);
  if (probe(prefix) != expected) return false;
  if (prefix.begin(1)) return false;
  prefix.learn(0, rate);
  if (probe(prefix) != expected) return false;

  prefix.learn(0, rate);
  worker.learn(0, rate);
  const auto next = probe(prefix);
  return next > 0 && next < expected && next == probe(worker);
}

bool websterWords() {
  using namespace silpack::webster;
  Bytes text = {0, 1, 2, 3, 10, 26, openingTag(Element::kHeadword)};
  const std::string words = "Ask a question ";
  text.insert(text.end(), words.begin(), words.end());
  text.push_back(closingTag(Element::kHeadword));
  const auto headingSize = text.size();
  for (int i = 0; i < 5; ++i) text.insert(text.end(), words.begin(), words.end());
  text.push_back(0xff);
  CommonWords sender, receiver;
  const auto shortText = sender.shorten(text);
  if (shortText.size() != headingSize + 5 * 3 + 1 ||
      !std::equal(shortText.begin(), shortText.begin() + static_cast<std::ptrdiff_t>(headingSize),
                  text.begin()))
    return false;
  const auto table = encodeSymbols([&](auto& coder) { sender.code(coder); });
  decodeSymbols(table, [&](auto& coder) { receiver.code(coder); });
  if (receiver.restore(shortText, text.size()) != text) return false;
  for (int i = 0; i < 32; ++i) text.push_back(static_cast<std::uint8_t>(i));
  CommonWords noRoom;
  return noRoom.shorten(text) == text;
}

bool dickensWords() {
  using namespace silpack::dickens;
  // One common word, two words to classify, a double occurrence, and a single one.
  const auto groups = clusterWordsByExchange({0, 1, 2, 3, 4, 0, 1, 2, 3, 0, 1, 2, 0}, 5, 4, 1);
  if (groups[0] != 4 || groups[1] >= 2 || groups[2] >= 2 || groups[3] != 2 || groups[4] != 3) return false;
  // In this sequence words 1 and 3 have identical predecessors. The
  // other two form the second pair. Both pairs should share a prefix.
  const auto paired = clusterWordsByExchange({0, 1, 2, 3, 0, 3, 2, 1, 0, 1, 2, 3, 0, 3, 2, 1}, 4, 4, 4);
  if ((paired[1] ^ paired[3]) != 1 || (paired[0] ^ paired[2]) != 1) return false;
  // More recurring words than can have codes of their own.
  Bytes text;
  for (int pass = 0; pass < 3; ++pass) {
    for (int i = 0; i < 100; ++i) {
      text.push_back(pass == 1 ? 'A' : 'a');
      text.push_back(static_cast<std::uint8_t>('a' + i / 26));
      text.push_back(static_cast<std::uint8_t>('a' + i % 26));
      text.push_back(' ');
    }
  }
  const std::string suffix = "Unusual words, aab  Aab! Aac's Faraway.\n\"Faraway,\" said Aab.";
  text.insert(text.end(), suffix.begin(), suffix.end());
  text.insert(text.end(), {kCapital, kEscape, kCodeStart, 0xFF});
  const auto coded = encodeWords(text);
  return std::find(coded.begin(), coded.end(), kCodeStart + kLiteralClass) != coded.end() &&
         decodeWords(coded, text.size()) == text;
}

// The second list starts with a literal copy marker, and the third has
// a different declaration. Only the first list should be regenerated.
bool sambaHeaders() {
  using namespace silpack;
  using namespace silpack::samba;
  const std::string label = "/*The following definitions come from  test/one.c  */\n\n";
  const std::string declaration = "int apply(int a, int b)";
  const std::string header =
      label + declaration + ";\n" + label + '\1' + '\0' + "literal\n" + label + "int fallback(void);\n";
  Bytes archive;
  const auto file = [&](const std::string& name, const std::string& contents) {
    const std::string path = "samba-2.2.3a/source/" + name + "\n";
    HeaderList list;
    list.names.assign(path.begin(), path.end());
    list.numbers.push_back({.size = contents.size()});
    const Bytes block = joinHeaders(list);
    archive.insert(archive.end(), block.begin(), block.end());
    archive.insert(archive.end(), contents.begin(), contents.end());
    archive.resize((archive.size() + kTarBlock - 1) / kTarBlock * kTarBlock);
  };
  // Two successive hunks only renumber messages in an earlier version.
  // The last line of each file starts with a literal marker at a position
  // where a generated line could occur.
  const std::string script =
      "a\nb\nc\necho configure:5: test\nd\ne\nf\nseparator\n"
      "g\nh\ni\n#line 13 file\nj\nk\nl\n#line \1 literal\n";
  const std::string patch =
      "@@ -10,7 +12,7 @@\n a\n b\n c\n-echo configure:14: test\n+echo configure:16: test\n"
      " d\n e\n f\n@@ -18,7 +20,7 @@\n g\n h\n i\n-#line 22 file\n+#line 24 file\n"
      " j\n k\n l\n\1literal\n";
  file("configure.patch", patch);
  file("configure", script);
  file("test/one.c", declaration + "\n{\n  return a + b;\n}\n");
  file("include/proto.h", header);
  file("codepages/UnicodeData-Latest.txt", "0041;LATIN CAPITAL LETTER A;Lu;0;L;;;;;N;;;;0061;\n");
  const auto package = unpack(archive);
  return package && package->rewrittenSizes.size() == 3 && package->rewrittenSizes[1] < patch.size() / 2 &&
         package->rewrittenSizes[2] < header.size() && packUp(*package, archive.size()) == archive;
}

bool sambaWordMemory() {
  using namespace silpack::samba;
  const std::string_view first = "/* receive packet from source */\n";
  const std::string_view second = "receive_pa";
  silpack::History history;
  text::TextState state(
      history,
      {{first.size(), text::TextKind::kCode}, {first.size() + second.size() + 12, text::TextKind::kCode}},
      text::TextState::IdentifierMatch::kEnabled);
  ScopeForecast scope;
  WordMemory words;
  for (auto snippet : {first, second}) {
    for (char c : snippet) {
      const auto byte = static_cast<std::uint8_t>(c);
      history.next(byte);
      state.next(byte);
      words.next(state, kNeutralOdds, scope);
    }
  }
  const auto result = words.probabilities();
  return result['c'] > result['b'] && result['c'] > result['t'];
}

bool sambaScope() {
  silpack::samba::ScopeForecast scope;
  silpack::text::SourceCodeState code;
  Bytes bytes;
  std::array<float, 256> base;
  base.fill(1.0f / 256.0f);
  const auto feed = [&](std::string_view text) {
    for (char c : text) {
      bytes.push_back(static_cast<std::uint8_t>(c));
      code.next(bytes);
      scope.observe(bytes, code);
      scope.forecast(bytes, base);
    }
  };
  const auto likes = [&](char c) { return scope.probabilities()[static_cast<std::size_t>(c)] > 1.0f / 256; };
  feed("struct Point { int x, y; };\nint len(struct Point *p) {\n return p->");
  if (!likes('x') || !likes('y') || likes('p')) return false;
  feed("x + p->y;\n}\nint side(int radius) {\n { int left; return ");
  if (!likes('l') || !likes('r')) return false;
  feed("left; } return ");
  if (likes('l') || !likes('r')) return false;
  feed("ra");
  if (!likes('d')) return false;
  scope.reset();
  return !likes('d');
}

constexpr std::string_view kRenamed = "p = make(); test(p); q = make(); test(";

// Check the token history before a match and the name substitution once the pattern repeats.
bool mozillaTokenHistory(bool repeat) {
  using namespace silpack;
  const auto sample = repeat ? kRenamed : kRenamed.substr(0, kRenamed.find('(') + 1);
  mozilla::File file{"example.js", mozilla::Kind::kText, Bytes(sample.begin(), sample.end())};
  History history;
  mozilla::MozillaTextModel script(history, {&file});
  text::TextState source(history, {{file.contents.size(), text::TextKind::kCode}},
                         text::TextState::IdentifierMatch::kEnabled);
  for (const auto byte : file.contents) {
    history.next(byte);
    source.next(byte);
    script.next(byte);
  }
  const auto& match = source.tokenMatch();
  if (match.hasGuess() != repeat || (repeat && match.guess(history.bytes()) != 'q')) return false;
  const auto& code = source.code();
  auto seven = hashOf({code.current(), 1});
  for (std::size_t age = 1; age <= 7; ++age) seven = hashOf({seven, code.previous(age)});
  const auto gap = hashOf({code.current(), 2, code.previous(2), code.previous(3)});
  const auto contexts = script.contexts();
  const auto item = std::ranges::find(contexts, "matching code", &Context::name);
  const auto previous = std::ranges::find(contexts, "matching code, last byte", &Context::name);
  if (item == contexts.end() || previous == contexts.end()) return false;
  const auto key = repeat ? hashOf({'q', match.quality(), match.relation(), code.insideToken(), 31}) : seven;
  const auto recent = repeat ? hashOf({'q', '(', match.quality() / 2, 7}) : gap;
  return item->value() == hashOf({key, 0}) && previous->value() == hashOf({recent, 0});
}

bool sambaTokenMatch() {
  silpack::text::TokenMatch match;
  Bytes bytes;
  const auto add = [&](char c) {
    bytes.push_back(static_cast<std::uint8_t>(c));
    match.next(bytes);
  };
  for (char c : kRenamed) add(c);
  if (!match.hasGuess() || match.guess(bytes) != 'q') return false;
  add('q');
  return match.hasGuess() && match.guess(bytes) == ')';
}

// The end of a file can fall in the middle of a name. Neither side may
// consult the following byte when choosing a continuation.
bool sambaCorrection() {
  std::string source;
  for (int i = 0; i < 56; ++i) {
    const std::string name = "field_" + std::to_string(i);
    source += "if (" + name + ") write_record(" + name + ", 0);\n";
  }
  const auto split = source.size() + 4;
  source += "namePending_2";
  for (int c = 0; c < 256; ++c) source += static_cast<char>(c);
  const Bytes input(source.begin(), source.end());
  constexpr silpack::BitProbability32 half = 1u << 31;
  const auto code = [&](silpack::SymbolCoder& coder, bool reading) {
    silpack::text::TokenCorrection model;
    Bytes seen;
    bool changed = false;
    for (std::size_t i = 0; i < input.size(); ++i) {
      if (i == 0 || i == split) model.beginFile(i);
      model.beginByte(seen);
      unsigned value = 0;
      for (int shift = 7; shift >= 0; --shift) {
        const auto base = shift == 5 ? 1u : half;
        const auto probability = model.predict(base);
        if (probability == 0 || (base == 1 && probability != base)) return false;
        changed |= probability != base;
        const int bit = coder.codeBit(reading ? 0 : (input[i] >> shift) & 1, probability);
        model.learn(bit);
        value = (value << 1) | static_cast<unsigned>(bit);
      }
      seen.push_back(static_cast<std::uint8_t>(value));
      model.endByte(seen);
    }
    return changed && seen == input;
  };
  bool valid = false;
  const auto payload = encodeSymbols([&](silpack::SymbolCoder& writer) { valid = code(writer, false); });
  return valid && decodeSymbols(payload, [&](silpack::SymbolCoder& reader) { return code(reader, true); });
}

bool pdfEscapes() {
  using silpack::text::PdfPage;
  for (unsigned byte = 0; byte < 256; ++byte) {
    const auto text = std::string("(a)Tj\n1.2 0 Td\n(x)Tj\n~~~\n~") + static_cast<char>(byte) + "abc\n~\n";
    const Bytes original(text.begin(), text.end());
    const auto packed = PdfPage{}.rewrite(original, true);
    if (PdfPage{}.rewrite(packed, false) != original) return false;
  }
  return true;
}

}  // namespace

void testText(Suite& suite) {
  suite.check(sparseBitCorrection(), "repeated slots, skipped bits and inherited correction weights");
  suite.check(websterWords(), "Webster common words, occupied codes and literal headings");
  suite.check(dickensWords(), "literal and recurring words with punctuation and escapes");
  suite.check(sambaHeaders(), "Samba generated headers, configure changes and literal markers");
  suite.check(sambaWordMemory(), "Samba words from comments reused in identifiers");
  suite.check(sambaScope(), "Samba in-scope locals, arguments and fields");
  suite.check(mozillaTokenHistory(false), "Mozilla script contexts fall back to token history");
  suite.check(mozillaTokenHistory(true), "Mozilla script contexts predict renamed identifiers");
  suite.check(sambaTokenMatch(), "Samba code with renamed variables");
  suite.check(sambaCorrection(), "Samba token odds, partial file endings and renamed arguments");
  suite.check(pdfEscapes(), "PDF move escape followed by any byte");
}

void roundTripText(Suite& suite) {
  // More than 64 distinct words exercise both the individual and the grouped word codes.
  std::string paragraph = "I couldn't, said Emma. \"Why?\"\r\n";
  for (char a = 'a'; a <= 'z'; ++a) {
    for (char b = 'a'; b <= 'h'; ++b) {
      paragraph += a;
      paragraph += b;
      paragraph += ' ';
    }
    paragraph += "the ";  // so that it counts as English
  }
  paragraph += "\r\n";
  const std::string book = paragraph + paragraph;
  suite.roundTrip("repeated paragraph", Bytes(book.begin(), book.end()));
  std::string books = "Project Gutenberg\r\n*END*\r\n";
  for (int i = 0; i < 24; ++i) books += "'Please don't stop--continue.'  Why?  Just a minute.  Yes.\r\n";
  books += "\r\nProject Gutenberg\r\n*END*\r\n";
  for (int i = 0; i < 36; ++i) books += "`Hello, friend!' I said. Hello - again.\r\n";
  const Bytes input(books.begin(), books.end());
  silpack::Array<unsigned> styles;
  silpack::dickens::book::transform(input, false, [&](silpack::ByteView body) {
    styles.push_back(silpack::dickens::book::style(body));
    return styles.back();
  });
  suite.check(styles.size() == 2 && (styles[0] & 4) && (styles[1] & 2), "two distinct book styles");
  suite.roundTrip("book boundaries, apostrophes, quotes and spacing", input);

  const std::string dictionary =
      "1913 Webster Unabridged Dictionary\n"
      "<p><hw>Ar*bor</hw>, <def>See <u>Tree</u>.</def></p>\n"
      "<p><hw>Tree</hw> <hw>Tree</hw> <def>Arbors and trees.</def></p>\n"
      "<hw></hw> <hw>Unfinished";
  suite.roundTrip("headwords with references and a truncated tag",
                  Bytes(dictionary.begin(), dictionary.end()));
}

}  // namespace tests
