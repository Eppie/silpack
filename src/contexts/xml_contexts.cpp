#include <algorithm>
#include <array>

#include "contexts/context.h"
#include "hash.h"

namespace xmlpack {

std::optional<std::uint64_t> expect(std::string_view whole, std::string_view soFar, char terminator,
                                    std::uint64_t field) {
  if (!whole.starts_with(soFar)) return std::nullopt;
  constexpr std::size_t kMaxAgreement = 6;
  const char next = soFar.size() < whole.size() ? whole[soFar.size()] : terminator;
  return hashOf({field, static_cast<std::uint8_t>(next), std::min(soFar.size(), kMaxAgreement)});
}

namespace {

using Hash = std::optional<std::uint64_t>;
using std::uint64_t;

/// The last `count` tags, ignoring the values between them, and what came since.
template <std::size_t count>
Hash tagHistory(const Document& d) {
  uint64_t hash = d.xml().sinceBracket();
  for (std::size_t age = 0; age < count; ++age) hash = hashOf({hash, d.xml().recentTag(age)});
  return hash;
}

template <std::size_t count>
Hash elementAndLastBytes(const Document& d) {
  constexpr uint64_t kMask = (uint64_t{1} << (8 * count)) - 1;
  return hashOf({d.xml().openElement(0), d.lastBytes() & kMask, d.xml().insideValue()});
}

/// The value so far, or the tag so far when inside a tag.
uint64_t soFar(const XmlState& xml) { return xml.insideValue() ? xml.valueHash() : xml.sinceBracket(); }

constexpr std::array kContexts = {
    // Tags.
    Context{"tag position",
            [](const Document& d) -> Hash {
              return hashOf({d.xml().openElement(0), d.xml().recentTag(0), d.xml().sinceBracket()});
            }},
    Context{"last 2 tags", tagHistory<2>},
    Context{"last 3 tags", tagHistory<3>},
    Context{"last 4 tags", tagHistory<4>},
    Context{"last 6 tags", tagHistory<6>},
    Context{"last 8 tags", tagHistory<8>},
    Context{"closing tag",
            [](const Document& d) -> Hash {
              const auto name = d.xml().closingName();
              if (!name) return std::nullopt;
              return expect(d.xml().openElementName(), *name, '>');
            }},
    Context{"3 open elements",
            [](const Document& d) -> Hash {
              const XmlState& xml = d.xml();
              return hashOf({xml.openElement(0), xml.openElement(1), xml.openElement(2), soFar(xml)});
            }},
    Context{"2 open elements, last 2 bytes",
            [](const Document& d) -> Hash {
              return hashOf({d.xml().openElement(0), d.xml().openElement(1), d.lastBytes() & 0xFFFF,
                             d.xml().insideValue()});
            }},
    Context{"element, last 1 byte", elementAndLastBytes<1>},
    Context{"element, last 2 bytes", elementAndLastBytes<2>},
    Context{"element, last 3 bytes", elementAndLastBytes<3>},
    Context{"bytes left in file",
            [](const Document& d) -> Hash {
              return hashOf({std::min<uint64_t>(d.tar().contentLeft(), 40), d.xml().recentTag(0),
                             d.xml().sinceBracket() & 0xFFFF});
            }},

    // Values: what goes in this field?
    Context{"value in field",
            [](const Document& d) -> Hash {
              const XmlState& xml = d.xml();
              if (!xml.insideValue()) return std::nullopt;
              return hashOf({xml.field(), xml.openElement(xml.insideAttribute() ? 0 : 1), xml.valueHash()});
            }},
    Context{"value after 1 value of the field",
            [](const Document& d) -> Hash {
              const XmlState& xml = d.xml();
              if (!xml.insideValue()) return std::nullopt;
              return hashOf({xml.field(), d.values().latest(xml.field()), xml.valueHash()});
            }},
    Context{"value after 2 values of the field",
            [](const Document& d) -> Hash {
              const XmlState& xml = d.xml();
              if (!xml.insideValue()) return std::nullopt;
              return hashOf({xml.field(), d.values().latest(xml.field()), d.values().secondLatest(xml.field()),
                             xml.valueHash()});
            }},
    Context{"value after preceding value",
            [](const Document& d) -> Hash {
              const XmlState& xml = d.xml();
              if (!xml.insideValue()) return std::nullopt;
              return hashOf({xml.field(), hashText(xml.precedingValue()), xml.valueHash()});
            }},
    Context{"length of value",
            [](const Document& d) -> Hash {
              const XmlState& xml = d.xml();
              if (!xml.insideValue()) return std::nullopt;
              return hashOf({xml.field(), xml.valueLength(), d.lastBytes() & 0xFF});
            }},

    // Repeats: these expect an earlier value again. What they learn is how often that is
    // right, so one statistic covers all values.
    Context{"repeat preceding value",
            [](const Document& d) -> Hash {
              const XmlState& xml = d.xml();
              if (!xml.insideValue()) return std::nullopt;
              return expect(xml.precedingValue(), xml.value(), xml.terminator(), xml.field());
            }},
    Context{"repeat recent value",
            [](const Document& d) -> Hash {
              const XmlState& xml = d.xml();
              if (!xml.insideValue()) return std::nullopt;
              for (const auto& earlier : xml.earlierValues()) {
                const auto context = expect(earlier, xml.value(), xml.terminator(), xml.field());
                if (context) return context;
              }
              return std::nullopt;
            }},
    // As in <a href="#NT-StringType">StringType</a>.
    Context{"repeat end of attribute",
            [](const Document& d) -> Hash {
              if (!d.xml().insideText()) return std::nullopt;
              const std::string_view attribute = d.values().lastAttribute();
              const auto separator = attribute.find_last_of("-#/_");
              if (separator == std::string_view::npos || separator + 1 >= attribute.size()) return std::nullopt;
              return expect(attribute.substr(separator + 1), d.xml().value(), '<');
            }},
};

}  // namespace

std::span<const Context> xmlContexts() { return kContexts; }

}  // namespace xmlpack
