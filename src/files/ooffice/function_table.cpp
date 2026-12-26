#include "files/ooffice/function_table.h"

#include <algorithm>

namespace silpack::ooffice {
namespace {

// Both lists get used from the end most of the time, so look from there.
void removeLast(std::vector<FunctionTable::Id>& ids, FunctionTable::Id id) {
  const auto found = std::find(ids.rbegin(), ids.rend(), id);
  if (found != ids.rend()) ids.erase(std::next(found).base());
}

}  // namespace

FunctionTable::Id FunctionTable::add(std::uint32_t address) {
  const auto id = static_cast<Id>(functions_.size());
  functions_.push_back({.address = address, .isPlaced = true});
  ids_[address] = id;
  unreferenced_.push_back(id);
  return id;
}

FunctionTable::Id FunctionTable::addAhead(std::optional<std::uint32_t> address, bool isImport) {
  const auto id = static_cast<Id>(functions_.size());
  functions_.push_back({.isReferenced = true, .isImport = isImport});
  if (address) ids_[*address] = id;
  ahead_[isImport].push_back(id);
  return id;
}

void FunctionTable::place(Id id, std::uint32_t address) {
  functions_[id].address = address;
  functions_[id].isPlaced = true;
  ids_[address] = id;
  removeLast(ahead_[functions_[id].isImport], id);
}

void FunctionTable::reference(Id id) {
  if (functions_[id].isReferenced) return;
  functions_[id].isReferenced = true;
  removeLast(unreferenced_, id);
}

}  // namespace silpack::ooffice
