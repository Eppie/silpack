#include "files/ooffice/function_table.h"

#include <algorithm>
#include <utility>

namespace silpack::ooffice {
namespace {

// Both lists get used from the end most of the time, so look from there.
void removeLast(std::vector<FunctionTable::Id>& ids, FunctionTable::Id id) {
  const auto found = std::find(ids.rbegin(), ids.rend(), id);
  if (found != ids.rend()) ids.erase(std::next(found).base());
}

}  // namespace

FunctionTable::Id FunctionTable::append(Function function) {
  const auto id = static_cast<Id>(functions_.size());
  const bool isImport = function.use == Use::kImport;
  function.number =
      (isImport ? kFirstImport : kFirstNumber) + static_cast<std::uint32_t>(names_[isImport].size());
  names_[isImport].push_back(id);
  functions_.push_back(std::move(function));
  return id;
}

std::optional<FunctionTable::Id> FunctionTable::named(std::uint32_t number) const {
  const bool isImport = number >= kFirstImport;
  const std::size_t index = number - (isImport ? kFirstImport : kFirstNumber);
  return index < names_[isImport].size() ? std::optional(names_[isImport][index]) : std::nullopt;
}

FunctionTable::Id FunctionTable::add(std::uint32_t address, bool isListed) {
  const Id id = append({.address = address, .isPlaced = true});
  ids_[address] = id;
  if (isListed) unreferenced_.push_back(id);
  return id;
}

FunctionTable::Id FunctionTable::addAhead(std::optional<std::uint32_t> address, Use use) {
  const Id id = append({.isReferenced = true, .use = use});
  if (address) ids_[*address] = id;
  ahead_[static_cast<std::size_t>(use)].push_back(id);
  return id;
}

void FunctionTable::place(Id id, std::uint32_t address) {
  functions_[id].address = address;
  functions_[id].isPlaced = true;
  ids_[address] = id;
  removeLast(ahead_[static_cast<std::size_t>(functions_[id].use)], id);
}

void FunctionTable::reference(Id id) {
  if (functions_[id].isReferenced) return;
  functions_[id].isReferenced = true;
  removeLast(unreferenced_, id);
}

}  // namespace silpack::ooffice
