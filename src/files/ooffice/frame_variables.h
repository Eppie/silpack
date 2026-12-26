#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace silpack::ooffice {

// The variables and arguments that the current function has accessed on the stack.
class FrameVariables {
 public:
  struct Variable {
    std::int32_t offset = 0;         // from the return address
    std::uint64_t lastAccess = 0;    // the form of the instruction
    std::uint64_t accessBefore = 0;  // the form of the one before that
    std::int32_t cameAfter = 0;      // the variable accessed before it the last time
    std::uint32_t accesses = 0;
    std::uint32_t accessedAt = 0;  // in instructions
  };

  void clear() { variables_.clear(); }

  void access(std::int32_t offset, std::uint64_t form, std::uint32_t now) {
    Variable variable{.offset = offset};
    const auto found = std::find_if(variables_.begin(), variables_.end(),
                                    [&](const Variable& v) { return v.offset == offset; });
    if (found != variables_.end()) variable = *found;
    variable.accessBefore = variable.lastAccess;
    variable.lastAccess = form;
    variable.cameAfter = last(1);
    ++variable.accesses;
    variable.accessedAt = now;
    if (found != variables_.end()) variables_.erase(found);
    if (variables_.size() == kMaxVariables) variables_.erase(variables_.begin());
    variables_.push_back(variable);
  }

  /// Least recently accessed first.
  const std::vector<Variable>& all() const { return variables_; }
  bool contains(std::int32_t offset) const {
    return std::any_of(variables_.begin(), variables_.end(),
                       [&](const Variable& v) { return v.offset == offset; });
  }
  /// The offset of a recently accessed variable, all of them different: 1 is the latest.
  std::int32_t last(std::size_t age) const {
    return age <= variables_.size() ? variables_[variables_.size() - age].offset : kNone;
  }
  static constexpr std::int32_t kNone = 1;

 private:
  static constexpr std::size_t kMaxVariables = 48;
  std::vector<Variable> variables_;
};

}  // namespace silpack::ooffice
