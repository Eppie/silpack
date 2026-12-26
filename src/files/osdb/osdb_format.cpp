#include "files/osdb/osdb_format.h"

#include "core/symbols/number_model.h"
#include "core/symbols/symbol_coder.h"
#include "files/osdb/test_table.h"

namespace silpack::osdb {
namespace {

void codeRecipe(SymbolCoder& coder, Recipe& recipe) {
  for (std::uint32_t& state : recipe.states) state = coder.codeEvenly(state, 31);
  // Most addresses are a little longer than the one before.
  NumberModel growth;
  std::int64_t last = 0;
  for (std::uint8_t& length : recipe.addressLengths) {
    last += growth.code(coder, length - last);
    length = static_cast<std::uint8_t>(last);
  }
}

}  // namespace

bool OsdbFormat::matches(ByteView input) const { return findRecipe(input).has_value(); }

void OsdbFormat::encode(ByteView input, ArithmeticEncoder& encoder) const {
  SymbolEncoder symbols(encoder);
  Recipe recipe = findRecipe(input).value();
  codeRecipe(symbols, recipe);
}

Bytes OsdbFormat::decode(ArithmeticDecoder& decoder, std::size_t /*size*/) const {
  SymbolDecoder symbols(decoder);
  Recipe recipe;
  codeRecipe(symbols, recipe);
  return makeTable(recipe);
}

}  // namespace silpack::osdb
