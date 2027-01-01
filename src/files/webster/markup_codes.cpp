#include "files/webster/markup_codes.h"

#include <array>
#include <stdexcept>

#include "core/fail.h"
#include "core/packed_texts.h"

namespace silpack::webster {
namespace {

// The order is part of the file format. Where one string starts with another, it comes first.
constexpr std::array<std::string_view, 128> kMeaningViews = {
    // Elements, in the order of the enumeration.
    "<hw>", "</hw>", "<def>", "</def>", "<pos><i>", "</i></pos>", "<sn><b>", "</b></sn>", "<blockquote>",
    "</blockquote>", "<col><b>", "</b></col>", "<cd>", "</cd>", "<sd><i>", "</i></sd>", "<plw><b>",
    "</b></plw>", "<wf>", "</wf>", "<singw><b>", "</b></singw>", "<item>", "</item>", "<row>", "</row>",
    "<p>", "</p>", "<grk>", "</grk>", "<u>", "</u>", "<i>", "</i>", "<b>", "</b>", "<sub>", "</sub>", "<sup>",
    "</sup>",
    // Other markup.
    "</p>\n<p>", "<BR> ",
    // Letters.
    "&ouml;", "&eacute;", "&aelig;", "&ibreve;", "&amacr;", "&imacr;", "&abreve;", "&ebreve;", "&emacr;",
    "&omacr;", "&adot;", "&etilde;", "&ubreve;", "&auml;", "&obreve;", "&euml;", "&osl;", "&umacr;",
    "&oelig;", "&esl;", "&ybreve;", "&egrave;", "&eth;", "&thorn;", "&ocirc;", "&oacute;", "&asl;", "&add;",
    "&aacute;", "&iuml;", "&oomac;", "&uuml;", "&AElig;", "&acirc;", "&usl;", "&aemacr;", "&ccedil;",
    "&ucirc;", "&ecirc;", "&nsm;", "&ymacr;", "&aring;", "&thlig;", "&agrave;", "&ntilde;", "&isl;", "&yogh;",
    "&oocr;", "&icirc;", "&udd;", "&uacute;", "&iacute;", "&OElig;", "&Eacute;", "&usdot;", "&rsdot;",
    "&tsdot;", "&dsdot;", "&usd;", "&nsdot;", "&atilde;", "&uring;", "&ugrave;", "&ograve;",
    // Other characters.
    "&fist;", "&radic;", "&deg;", "&sect;", "&prime;", "&lsquo;", "&frac12;", "&and;", "&bar;", "&pound;",
    "&?;", "&alpha;", "&phi;", "&frac14;", "&ssmile;", "&UPSILON;", "&flat;", "&pi;", "&DELTA;", "&theta;",
    "&sharp;", "&beta;"};
constexpr PackedTexts<kMeaningViews> kMeanings;

constexpr std::uint8_t kFirstCode = 128;
constexpr std::uint8_t kFirstLetter = kLineBreak + 1;
constexpr std::uint8_t kLetters = 64;
constexpr std::size_t kEscapes = kFirstLetter - kFirstCode;
static_assert([] {
  for (std::size_t i = 0; i < kMeanings.size(); ++i) {
    if (kMeanings[i].empty() || kMeanings[i].front() != (i < kEscapes ? '<' : '&')) return false;
  }
  return true;
}());
static_assert(kMeanings[kNewParagraph - kFirstCode] == "</p>\n<p>");
static_assert(kMeanings[kFirstLetter - kFirstCode + kLetters - 1] == "&ograve;");

constexpr std::uint8_t kEscape = 0x02;  // before a byte that would mean something else here

bool needsEscape(std::uint8_t byte) { return byte >= kFirstCode || byte == kEscape; }

/// The number of the string that `text` starts with, or that of none.
std::size_t findMeaning(std::string_view text) {
  if (text.front() != '<' && text.front() != '&') return kMeanings.size();
  // The new paragraph goes before the end of one.
  if (text.starts_with(kMeanings[kNewParagraph - kFirstCode])) return kNewParagraph - kFirstCode;
  // Tags precede the ampersand escapes in the code table.
  const bool tag = text.front() == '<';
  const std::size_t end = tag ? kEscapes : kMeanings.size();
  for (std::size_t i = tag ? 0 : kEscapes; i < end; ++i) {
    if (text.starts_with(kMeanings[i])) return i;
  }
  return kMeanings.size();
}

}  // namespace

std::uint8_t plainLetter(std::uint8_t code) {
  if (code < kFirstLetter || code >= kFirstLetter + kLetters) return 0;
  return static_cast<std::uint8_t>(kMeanings[code - kFirstCode][1] | 0x20);
}

Bytes shortenMarkup(ByteView text) {
  Bytes shortened;
  shortened.reserve(text.size());
  std::string_view rest = asText(text);
  while (!rest.empty()) {
    if (const std::size_t i = findMeaning(rest); i < kMeanings.size()) {
      shortened.push_back(static_cast<std::uint8_t>(kFirstCode + i));
      rest.remove_prefix(kMeanings[i].size());
      continue;
    }
    const auto byte = static_cast<std::uint8_t>(rest.front());
    if (needsEscape(byte)) shortened.push_back(kEscape);
    shortened.push_back(byte);
    rest.remove_prefix(1);
  }
  return shortened;
}

Bytes expandMarkup(ByteView shortened) {
  Bytes text;
  text.reserve(shortened.size() * 3 / 2);
  for (std::size_t i = 0; i < shortened.size(); ++i) {
    if (shortened[i] == kEscape) {
      if (i + 1 == shortened.size() || !needsEscape(shortened[i + 1]))
        fail("invalid Webster markup escape");
      text.push_back(shortened[++i]);
    } else if (shortened[i] >= kFirstCode) {
      const std::string_view meaning = kMeanings[shortened[i] - kFirstCode];
      text.insert(text.end(), meaning.begin(), meaning.end());
    } else {
      text.push_back(shortened[i]);
    }
  }
  return text;
}

}  // namespace silpack::webster
