#pragma once

#include <cstddef>
#include <optional>

#include "core/bytes.h"
#include "files/samba/screenshot.h"

namespace silpack::samba {

/// Finds the screenshot that a picture was made from. The picture is given as shades of gray.
/// Returns nothing if render() would not give back most of it.
std::optional<Screenshot> findScreenshot(const Bytes& picture, std::size_t width, std::size_t height);

}  // namespace silpack::samba
