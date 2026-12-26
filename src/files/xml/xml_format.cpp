#include "files/xml/xml_format.h"

#include "files/xml/member_order.h"
#include "files/xml/xml_model.h"

namespace silpack::xml {

bool XmlFormat::matches(ByteView input) const { return hasOriginalOrder(input); }

Bytes XmlFormat::prepare(ByteView input) const { return reorderMembers(input); }

Bytes XmlFormat::restore(Bytes prepared) const { return restoreMemberOrder(prepared); }

std::unique_ptr<FileModel> XmlFormat::makeModel(const History& history) const {
  return std::make_unique<XmlModel>(history);
}

}  // namespace silpack::xml
