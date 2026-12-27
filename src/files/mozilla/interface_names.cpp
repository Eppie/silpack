#include "files/mozilla/interface_names.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace silpack::mozilla {
namespace {

// How the compiler writes a type, for each kind of type in a type library, in the order of their
// numbers. P stands for a pointer, R for a reference, C for something constant, and U for unsigned.
struct TypeName {
  std::string_view input;
  std::string_view output;
};
constexpr std::array<TypeName, 26> kTypeNames = {{
    {"c", "Pc"},
    {"s", "Ps"},
    {"i", "Pi"},
    {"l", "Pl"},
    {"Uc", "PUc"},
    {"Us", "PUs"},
    {"Ui", "PUi"},
    {"Ul", "PUl"},
    {"f", "Pf"},
    {"d", "Pd"},
    {"i", "Pi"},
    {"c", "Pc"},
    {"Us", "PUs"},
    {"Pv", "PPv"},
    {"RC4nsID", "PP4nsID"},
    {"RC9nsAString", "R9nsAString"},
    {"PCc", "PPc"},
    {"PCUs", "PPUs"},
    {"P", "PP"},
    {"Pv", "PPv"},
    {"P", "PP"},
    {"PCc", "PPc"},
    {"PCUs", "PPUs"},
    {"RC10nsACString", "R10nsACString"},
    {"RC10nsACString", "R10nsACString"},
    {"RC9nsAString", "R9nsAString"},
}};

std::string withLength(std::string_view name) { return std::to_string(name.size()) + std::string(name); }

std::string nameOfType(const TypeLibrary& library, const TypeLibrary::Parameter& parameter) {
  const bool isOutput = (parameter.flags & kIsOutput) != 0;
  std::string result;
  for (std::size_t i = 0; i < parameter.type.size(); i += 1 + typeDetails(parameter.type[i])) {
    const std::size_t kind = parameter.type[i] & kTypeMask;
    if (kind < kTypeNames.size()) result += isOutput ? kTypeNames[kind].output : kTypeNames[kind].input;
    if (kind == kInterfaceType) {
      const std::size_t number = parameter.type[i + 1] * std::size_t{256} + parameter.type[i + 2];
      if (number > 0 && number <= library.interfaces.size())
        result += withLength(library.interfaces[number - 1].name);
    }
  }
  return result;
}

}  // namespace

Bytes namesOfMethods(const std::vector<TypeLibrary>& libraries) {
  std::string names;
  for (const TypeLibrary& library : libraries) {
    for (const TypeLibrary::Interface& interface : library.interfaces) {
      // The class nsFile is likely to be the one that has the methods of nsIFile.
      std::string owner = interface.name;
      if (owner.starts_with("nsI")) owner.erase(2, 1);
      for (const TypeLibrary::Method& method : interface.methods) {
        if (method.name.empty()) continue;
        if (method.flags & kIsGetter) names += "Get";
        if (method.flags & kIsSetter) names += "Set";
        const char first = method.name[0];
        names += first >= 'a' && first <= 'z' ? static_cast<char>(first - 'a' + 'A') : first;
        names += method.name.substr(1) + "__" + withLength(owner) + "X";
        // The last one is the result, which is not part of the name.
        for (std::size_t i = 0; i + 1 < method.parameters.size(); ++i)
          names += nameOfType(library, method.parameters[i]);
        if (method.parameters.size() <= 1) names += "v";
        names += '\0';
      }
    }
  }
  return {names.begin(), names.end()};
}

}  // namespace silpack::mozilla
