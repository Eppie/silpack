#include "files/all_formats.h"

#include <optional>
#include <string>
#include <string_view>
#include <utility>

#include "core/hash.h"
#include "core/symbols/number_model.h"
#include "core/symbols/symbol_coder.h"
#include "files/nci/molecule.h"
#include "files/nci/molecule_coder.h"

namespace silpack::nci {
namespace {

std::string_view asText(ByteView bytes) {
  return {reinterpret_cast<const char*>(bytes.data()), bytes.size()};
}

/// Everything up to and including the next line that ends a record.
std::string_view firstRecord(std::string_view text) {
  const auto end = text.find(kRecordEnd);
  return end == std::string_view::npos ? text : text.substr(0, end + kRecordEnd.size());
}

// Codes records one after another, in either direction.
class RecordCoder {
 public:
  explicit RecordCoder(SymbolCoder& coder) : coder_(coder), molecules_(coder) {}

  /// The last record of the file may lack its final newline. It is coded as if it was
  /// there: decode() then returns one character too many.
  void encode(std::string_view record, std::optional<Molecule> molecule) {
    if (!molecule) molecule = readRecord(std::string(record) + '\n');
    coder_.code(isMolecule_, molecule.has_value(), {0});
    if (molecule) {
      molecules_.code(*molecule);
    } else {
      codeOther(std::string(record));
    }
  }

  std::string decode() {
    if (!coder_.code(isMolecule_, 0, {0})) return codeOther({});
    Molecule molecule;
    molecules_.code(molecule);
    return writeRecord(molecule);
  }

 private:
  std::string codeOther(std::string text) {
    text.resize(static_cast<std::size_t>(size_.code(coder_, static_cast<std::int64_t>(text.size()))));
    std::uint64_t last = 0;
    for (char& c : text) {
      const auto byte = static_cast<std::uint8_t>(c);
      c = static_cast<char>(
          coder_.code(other_, byte, {last & 0xFF, last & 0xFFFF, last & 0xFFFFFF, last & 0xFFFFFFFF}));
      last = last << 8 | static_cast<std::uint8_t>(c);
    }
    return text;
  }

  SymbolCoder& coder_;
  MoleculeCoder molecules_;
  SymbolModel isMolecule_{{.bits = 1, .contexts = 1}};
  NumberModel size_;
  SymbolModel other_{{.bits = 8, .contexts = 4}};
};

bool tryEncode(ByteView input, ArithmeticEncoder& encoder) {
  auto text = asText(input);
  const auto first = firstRecord(text);
  auto molecule = readRecord(first);
  if (!molecule) return false;
  SymbolEncoder symbols(encoder);
  RecordCoder records(symbols);
  records.encode(first, std::move(molecule));
  text.remove_prefix(first.size());
  while (!text.empty()) {
    const std::string_view record = firstRecord(text);
    records.encode(record, readRecord(record));
    text.remove_prefix(record.size());
  }
  return true;
}

Bytes decode(ArithmeticDecoder& decoder, std::size_t size) {
  SymbolDecoder symbols(decoder);
  RecordCoder records(symbols);
  Bytes output;
  output.reserve(size);
  while (output.size() < size) {
    const std::string record = records.decode();
    output.insert(output.end(), record.begin(), record.end());
  }
  output.resize(size);
  return output;
}

}  // namespace

// The Silesia file `nci`: 8,964 molecules from the database of the National Cancer
// Institute. Codes each one as a molecule. Text that is not a molecule is coded as text.
const FileFormat kFormat{tryEncode, decode};

}  // namespace silpack::nci
