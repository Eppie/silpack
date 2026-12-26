#include "files/mozilla/text_model.h"

#include "core/contexts/text_contexts.h"

namespace silpack::mozilla {

std::vector<Context> TextModel::contexts() const {
  std::vector<Context> contexts;
  bindContexts(textContexts(), words_, contexts);
  return contexts;
}

std::vector<Aspect> TextModel::aspects() const { return {}; }

}  // namespace silpack::mozilla
