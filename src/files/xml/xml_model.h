#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#include "core/model/text_forecast.h"
#include "files/xml/xml_document.h"

namespace silpack::xml {

// What the shared model gets to know about `xml`.
class XmlModel final : public TextForecast {
 public:
  explicit XmlModel(const History& history) : TextForecast(history), document_(history) {}

  void next(std::uint8_t byte) override;
  std::vector<Context> refinerContexts() const override;

  std::vector<Context> contexts() const override;
  std::vector<Aspect> aspects() const override;
  std::vector<Aspect> mainAspects() const override;

  std::uint64_t currentUnit() const override;
  const Bytes* plainText() const override { return &document_.words().plainText(); }
  bool insidePlainText() const override { return insideText(); }

 private:
  bool insideText() const { return document_.part() == XmlDocument::Part::kText; }
  std::size_t part() const { return static_cast<std::size_t>(document_.part()); }
  std::size_t fileKind() const { return static_cast<std::size_t>(document_.tar().fileKind()); }
  std::size_t elementClass() const;
  std::size_t placeInUnit() const;

  XmlDocument document_;
};

}  // namespace silpack::xml
