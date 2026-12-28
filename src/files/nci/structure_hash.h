#pragma once

#include <cstdint>

#include "files/nci/molecule.h"

namespace silpack::nci {

/// The 64 bits that the catalog identifies a structure by. They follow from the elements, bonds and
/// charges, whatever the order of the atoms. The rules for charges were inferred from the corpus, so
/// other molecules can have a different one in their record.
std::uint64_t structureHash(const Molecule& molecule);

}  // namespace silpack::nci
