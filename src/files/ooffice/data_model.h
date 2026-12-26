#pragma once

#include <memory>

#include "core/file_format.h"
#include "core/file_model.h"

namespace silpack::ooffice {

// How to predict the data around the code byte by byte: a mix of texts and tables of 32-bit
// numbers.
class DataFormat final : public FileFormat {
 public:
  std::unique_ptr<FileModel> makeModel(const History& history) const override;
};

}  // namespace silpack::ooffice
