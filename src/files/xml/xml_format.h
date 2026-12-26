#pragma once

#include <memory>

#include "core/file_format.h"

namespace silpack::xml {

// The Silesia file `xml`: a tar of 21 XML files.
class XmlFormat final : public FileFormat {
 public:
  bool matches(ByteView input) const override;
  Bytes prepare(ByteView input) const override;
  Bytes restore(Bytes prepared) const override;
  std::unique_ptr<FileModel> makeModel(const History& history) const override;
};

}  // namespace silpack::xml
