#include "files/dickens/english_model.h"

#include "core/contexts/text_contexts.h"

namespace silpack::dickens {

std::vector<Context> EnglishModel::contexts() const {
  std::vector<Context> contexts;
  bindContexts(textContexts(), words_, contexts);
  return contexts;
}

}  // namespace silpack::dickens
