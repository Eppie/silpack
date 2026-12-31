#pragma once

#include <span>

#include "core/contexts/context.h"
#include "files/xml/xml_document.h"

namespace silpack::xml {

using XmlContext = ContextOf<XmlDocument>;

/// Tags, and the values of fields.
std::span<const XmlContext> xmlContexts();
/// What the tags around a word say about it. The words alone are in plainTextContexts().
std::span<const XmlContext> wordContexts();
/// Particular files: the baseball statistics and the TPC data.
std::span<const XmlContext> dataContexts();

}  // namespace silpack::xml
