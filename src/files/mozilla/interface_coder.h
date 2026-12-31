#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <string>
#include <unordered_map>

#include "core/array.h"
#include "core/bytes.h"
#include "core/symbols/field_model.h"
#include "core/symbols/number_model.h"
#include "core/symbols/symbol_coder.h"
#include "files/mozilla/type_library.h"

namespace silpack::mozilla {

// Codes the interfaces of components, in either direction: everything but their ids.
class InterfaceCoder {
 public:
  explicit InterfaceCoder(SymbolCoder& coder);

  void code(TypeLibrary& library);

 private:
  // The kinds of names.
  enum NameKind : std::uint64_t { kInterfaceName, kMethodName, kConstantName };

  // A method or a constant that has been coded.
  struct Past {
    std::string name;
    std::uint64_t flags = 0;
    std::uint64_t types = 0;  // hash of all parameters
    std::int64_t value = 0;
  };

  void codeDescription(TypeLibrary::Interface& interface);
  void codeMethod(TypeLibrary::Method& method);
  void codeParameters(TypeLibrary::Method& method);
  void codeConstant(TypeLibrary::Constant& constant);
  /// `previous` is a name that this one may resemble.
  void codeName(std::string& name, NameKind kind, const std::string& previous);
  /// Codes a byte. The first context says what it is about. `guess` is what it probably is, or -1.
  std::uint32_t codeFact(std::uint32_t value, int guess, std::initializer_list<std::uint64_t> contexts);
  std::size_t codeCount(std::size_t count, std::uint64_t about, std::uint64_t context = 0);
  void remember(Past past);

  SymbolCoder& coder_;
  FieldModel letters_;
  FieldModel facts_;
  NumberModel numbers_;

  // About all names.
  std::string text_;                                         // one after the other
  std::unordered_map<std::uint64_t, std::size_t> lastSeen_;  // positions after the same letters
  std::unordered_map<std::string, Past> methods_;            // by name
  // The interface that a parameter had, by its place and the name of the method or its last word.
  std::unordered_map<std::uint64_t, std::string> usualInterface_;

  // About the current library and interface.
  std::unordered_map<std::string, std::size_t> numberOf_;  // of an interface
  const TypeLibrary* library_ = nullptr;
  std::string interfaceName_;
  std::array<Past, 2> past_;  // the latest first
};

// Codes the ids of interfaces. They look random, but most of them are in the programs, too.
class InterfaceIdCoder {
 public:
  /// `constants` are those of all programs.
  InterfaceIdCoder(SymbolCoder& coder, ByteView constants);

  /// Everything else about the interfaces must be there already.
  void code(TypeLibrary& library);

 private:
  using Id = TypeLibrary::Id;

  void codeId(TypeLibrary::Interface& interface);

  SymbolCoder& coder_;
  FieldModel bytes_;
  // How the ids in the constants go on after some of their bytes.
  std::unordered_map<std::uint64_t, Array<std::uint8_t>> idsAfter_;
  std::unordered_map<std::string, Id> idOf_;  // by the name of the interface
  Id lastId_{};
};

}  // namespace silpack::mozilla
