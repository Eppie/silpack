#pragma once

#include <cstdint>
#include <optional>
#include <vector>

#include "core/bytes.h"

namespace silpack::ooffice {

// The relocation table lists where the program holds absolute addresses, in case it has to be
// loaded elsewhere. For every page of 4096 bytes that has any, there is a block with the offsets in
// the page. As the addresses can be told from other numbers, the table hardly needs to be stored.

/// The places in the table, if writing them again gives the same table.
std::optional<std::vector<std::uint32_t>> readRelocations(ByteView table);

/// `relocationRvas` must be sorted.
Bytes writeRelocations(const std::vector<std::uint32_t>& relocationRvas);

}  // namespace silpack::ooffice
