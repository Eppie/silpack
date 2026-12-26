#include "files/samba/section.h"

#include <initializer_list>

namespace silpack::samba {

TextKind textKindOf(std::string_view fileName) {
  const std::string_view name = fileName.substr(fileName.rfind('/') + 1);
  const auto endsWith = [&](std::initializer_list<std::string_view> endings) {
    for (const std::string_view ending : endings) {
      if (name.ends_with(ending)) return true;
    }
    return false;
  };
  if (endsWith({".c", ".h", ".idl", ".struct", ".y", ".awk", ".pl", ".exp"})) return TextKind::kCode;
  if (endsWith({".html", ".sgml", ".dtd", ".mod", ".ent", ".dcl", ".dsl"})) return TextKind::kMarkup;
  if (endsWith({".1", ".5", ".7", ".8"})) return TextKind::kManual;
  if (endsWith({".tex"})) return TextKind::kTex;
  if (endsWith({".txt", ".doc"})) return TextKind::kPlain;
  if (fileName.find("docs/") != std::string_view::npos && name.find('.') == std::string_view::npos) return TextKind::kPlain;
  return TextKind::kScript;
}

}  // namespace silpack::samba
