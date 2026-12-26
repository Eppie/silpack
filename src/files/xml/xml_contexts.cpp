#include <algorithm>
#include <array>

#include "core/hash.h"
#include "files/xml/contexts.h"

namespace silpack::xml {
namespace {

using Hash = std::optional<std::uint64_t>;
using std::uint64_t;

/// The last `count` tags, ignoring the values between them, and what came since.
template <std::size_t count>
Hash tagHistory(const XmlDocument& d) {
  uint64_t hash = d.xml().sinceBracket();
  for (std::size_t age = 0; age < count; ++age) hash = hashOf({hash, d.xml().recentTag(age)});
  return hash;
}

template <std::size_t count>
Hash elementAndLastBytes(const XmlDocument& d) {
  constexpr uint64_t kMask = (uint64_t{1} << (8 * count)) - 1;
  return hashOf({d.xml().openElement(0), d.history().lastBytes() & kMask, d.xml().insideValue()});
}

/// The value so far, or the tag so far when inside a tag.
uint64_t soFar(const XmlState& xml) { return xml.insideValue() ? xml.valueHash() : xml.sinceBracket(); }

constexpr std::array kContexts = {
    // Tags.
    XmlContext{"tag position",
               [](const XmlDocument& d) -> Hash {
                 return hashOf({d.xml().openElement(0), d.xml().recentTag(0), d.xml().sinceBracket()});
               }},
    XmlContext{"last 2 tags", tagHistory<2>},
    XmlContext{"last 3 tags", tagHistory<3>},
    XmlContext{"last 4 tags", tagHistory<4>},
    XmlContext{"last 6 tags", tagHistory<6>},
    XmlContext{"last 8 tags", tagHistory<8>},
    XmlContext{"closing tag",
               [](const XmlDocument& d) -> Hash {
                 const auto name = d.xml().closingName();
                 if (!name) return std::nullopt;
                 return expect(d.xml().openElementName(), *name, '>');
               }},
    XmlContext{"3 open elements",
               [](const XmlDocument& d) -> Hash {
                 const XmlState& xml = d.xml();
                 return hashOf({xml.openElement(0), xml.openElement(1), xml.openElement(2), soFar(xml)});
               }},
    XmlContext{"2 open elements, last 2 bytes",
               [](const XmlDocument& d) -> Hash {
                 return hashOf({d.xml().openElement(0), d.xml().openElement(1),
                                d.history().lastBytes() & 0xFFFF, d.xml().insideValue()});
               }},
    XmlContext{"element, last 1 byte", elementAndLastBytes<1>},
    XmlContext{"element, last 2 bytes", elementAndLastBytes<2>},
    XmlContext{"element, last 3 bytes", elementAndLastBytes<3>},
    XmlContext{"bytes left in file",
               [](const XmlDocument& d) -> Hash {
                 return hashOf({std::min<uint64_t>(d.tar().contentLeft(), 40), d.xml().recentTag(0),
                                d.xml().sinceBracket() & 0xFFFF});
               }},

    XmlContext{"kind of file, last 2 bytes",
               [](const XmlDocument& d) -> Hash {
                 return hashOf({static_cast<uint64_t>(d.tar().fileKind()), d.history().lastBytes() & 0xFFFF});
               }},
    XmlContext{"text or attribute",
               [](const XmlDocument& d) -> Hash {
                 return hashOf({d.xml().insideText(), d.xml().insideAttribute()});
               }},
    XmlContext{"element, column, last byte",
               [](const XmlDocument& d) -> Hash {
                 return hashOf({std::min<uint64_t>(d.history().column(), 200), d.history().lastBytes() & 0xFF,
                                d.xml().openElement(0)});
               }},
    XmlContext{"element, column, line above",
               [](const XmlDocument& d) -> Hash {
                 return hashOf({std::min<uint64_t>(d.history().column(), 200),
                                std::min<uint64_t>(d.history().previousColumn(), 200) / 2,
                                !d.words().letters().empty(), d.xml().openElement(0)});
               }},

    // Values: what goes in this field?
    XmlContext{"value in field",
               [](const XmlDocument& d) -> Hash {
                 const XmlState& xml = d.xml();
                 if (!xml.insideValue()) return std::nullopt;
                 return hashOf(
                     {xml.field(), xml.openElement(xml.insideAttribute() ? 0 : 1), xml.valueHash()});
               }},
    XmlContext{"value after 1 value of the field",
               [](const XmlDocument& d) -> Hash {
                 const XmlState& xml = d.xml();
                 if (!xml.insideValue()) return std::nullopt;
                 return hashOf({xml.field(), d.values().latest(xml.field()), xml.valueHash()});
               }},
    XmlContext{"value after 2 values of the field",
               [](const XmlDocument& d) -> Hash {
                 const XmlState& xml = d.xml();
                 if (!xml.insideValue()) return std::nullopt;
                 return hashOf({xml.field(), d.values().latest(xml.field()),
                                d.values().secondLatest(xml.field()), xml.valueHash()});
               }},
    XmlContext{"value after preceding value",
               [](const XmlDocument& d) -> Hash {
                 const XmlState& xml = d.xml();
                 if (!xml.insideValue()) return std::nullopt;
                 return hashOf({xml.field(), hashText(xml.precedingValue()), xml.valueHash()});
               }},
    XmlContext{"length of value",
               [](const XmlDocument& d) -> Hash {
                 const XmlState& xml = d.xml();
                 if (!xml.insideValue()) return std::nullopt;
                 return hashOf({xml.field(), xml.valueLength(), d.history().lastBytes() & 0xFF});
               }},

    // Repeats: these expect an earlier value again. What they learn is how often that is
    // right, so one statistic covers all values.
    XmlContext{"repeat preceding value",
               [](const XmlDocument& d) -> Hash {
                 const XmlState& xml = d.xml();
                 if (!xml.insideValue()) return std::nullopt;
                 return expect(xml.precedingValue(), xml.value(), xml.terminator(), xml.field());
               }},
    XmlContext{"repeat recent value",
               [](const XmlDocument& d) -> Hash {
                 const XmlState& xml = d.xml();
                 if (!xml.insideValue()) return std::nullopt;
                 for (const auto& earlier : xml.earlierValues()) {
                   const auto context = expect(earlier, xml.value(), xml.terminator(), xml.field());
                   if (context) return context;
                 }
                 return std::nullopt;
               }},
    // As in <a href="#NT-StringType">StringType</a>.
    XmlContext{"repeat end of attribute",
               [](const XmlDocument& d) -> Hash {
                 if (!d.xml().insideText()) return std::nullopt;
                 const std::string_view attribute = d.values().lastAttribute();
                 const auto separator = attribute.find_last_of("-#/_");
                 if (separator == std::string_view::npos || separator + 1 >= attribute.size())
                   return std::nullopt;
                 return expect(attribute.substr(separator + 1), d.xml().value(), '<');
               }},
};

}  // namespace

std::span<const XmlContext> xmlContexts() { return kContexts; }

}  // namespace silpack::xml
