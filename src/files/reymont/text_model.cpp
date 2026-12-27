#include "files/reymont/text_model.h"

#include "core/contexts/text_contexts.h"

namespace silpack::reymont {

std::vector<Context> TextModel::contexts() const {
  std::vector<Context> contexts;
  bindContexts(textContexts(), words_, contexts);
  return contexts;
}

}  // namespace silpack::reymont
