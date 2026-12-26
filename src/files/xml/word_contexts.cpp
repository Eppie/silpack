#include <algorithm>
#include <array>
#include <string>

#include "core/hash.h"
#include "files/xml/contexts.h"

namespace silpack::xml {
namespace {

using Hash = std::optional<std::uint64_t>;
using std::uint64_t;

/// Adds something to the current word.
template <auto extra>
Hash wordAnd(const XmlDocument& d) {
  if (!d.xml().insideText()) return std::nullopt;
  return hashOf({d.words().current(), extra(d)});
}

constexpr bool kIgnoreCase = true;

constexpr std::array kContexts = {
    XmlContext{"word, element, last byte", wordAnd<[](const XmlDocument& d) {
                 return hashOf({d.xml().openElement(0), d.history().lastBytes() & 0xFF});
               }>},
    XmlContext{"word + 1 before, element, whether at the start", wordAnd<[](const XmlDocument& d) {
                 return hashOf({d.words().previous(1), d.xml().openElement(0), d.xml().valueLength() == 0});
               }>},
    XmlContext{
        "word + 1 before, last tag",
        wordAnd<[](const XmlDocument& d) { return hashOf({d.words().previous(1), d.xml().recentTag(0)}); }>,
        kIgnoreCase},
    XmlContext{
        "word, column",
        wordAnd<[](const XmlDocument& d) { return std::min<uint64_t>(d.history().column(), 200) / 4; }>},
    XmlContext{"word, speaker", wordAnd<[](const XmlDocument& d) { return d.values().speaker(); }>,
               kIgnoreCase},

    XmlContext{"previous word, last 2 bytes",
               [](const XmlDocument& d) -> Hash {
                 if (!d.xml().insideText()) return std::nullopt;
                 return hashOf({d.words().previous(1), d.history().lastBytes() & 0xFFFF});
               }},
    XmlContext{"lengths of 2 words",
               [](const XmlDocument& d) -> Hash {
                 const WordState& words = d.words();
                 if (!d.xml().insideText()) return std::nullopt;
                 return hashOf({words.letters().size(), words.previousLetters().size(),
                                d.history().lastBytes() & 0xFF,
                                static_cast<std::uint8_t>(words.punctuation())});
               }},
    // As in <termref def="dt-element">the element</termref>.
    XmlContext{"word also in attribute",
               [](const XmlDocument& d) -> Hash {
                 const std::string& letters = d.words().letters();
                 if (!d.xml().insideText() || letters.size() < 2) return std::nullopt;
                 std::string attribute = d.values().lastAttribute();
                 for (char& c : attribute) {
                   if (c >= 'A' && c <= 'Z') c = static_cast<char>(c | 0x20);
                 }
                 const auto found = attribute.find(letters);
                 if (found == std::string::npos) return std::nullopt;
                 return expect(std::string_view(attribute).substr(found), letters, '<');
               },
               kIgnoreCase},
};

}  // namespace

std::span<const XmlContext> wordContexts() { return kContexts; }

}  // namespace silpack::xml
