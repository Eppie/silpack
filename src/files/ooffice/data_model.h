#pragma once

#include <memory>

#include "core/file_model.h"

namespace silpack::ooffice {

// How to predict the data around the code byte by byte: a mix of texts and tables of 32-bit
// numbers.
std::unique_ptr<FileModel> makeDataModel(const History& history);

}  // namespace silpack::ooffice
