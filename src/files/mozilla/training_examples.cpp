#include "files/mozilla/training_examples.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_set>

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

bool isWordLetter(char c) {
  return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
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

Bytes listWords(ByteView text) {
  constexpr std::size_t kShortestString = 3, kLongestString = 80;
  constexpr std::size_t kShortestWord = 4;
  const std::string_view all(reinterpret_cast<const char*>(text.data()), text.size());
  Bytes list;
  std::unordered_set<std::string_view> known;
  const auto add = [&](std::string_view word) {
    if (!known.insert(word).second) return;
    list.insert(list.end(), word.begin(), word.end());
    list.push_back(0);
  };

  for (std::size_t i = 0; i < all.size(); ++i) {
    const char quote = all[i];
    if (quote != '"' && quote != '\'') continue;
    const std::string_view next = all.substr(i + 1, kLongestString + 1);
    const std::size_t length = next.find_first_of(quote == '"' ? "\"\n" : "'\n");
    if (length == std::string_view::npos || next[length] != quote || length < kShortestString) continue;
    add(next.substr(0, length));
    i += length + 1;
  }
  known.clear();
  for (std::size_t start = 0; start < all.size();) {
    const auto begin = all.begin() + static_cast<std::ptrdiff_t>(start);
    const auto length = static_cast<std::size_t>(std::find_if_not(begin, all.end(), isWordLetter) - begin);
    if (length >= kShortestWord) add(all.substr(start, length));
    start += length + 1;
  }
  return list;
}

}  // namespace silpack::mozilla
