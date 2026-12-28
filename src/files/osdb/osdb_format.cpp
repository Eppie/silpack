#include "files/all_formats.h"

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

bool matches(ByteView input) { return findRecipe(input).has_value(); }

void encode(ByteView input, ArithmeticEncoder& encoder) {
  SymbolEncoder symbols(encoder);
  Recipe recipe = findRecipe(input).value();
  codeRecipe(symbols, recipe);
}

Bytes decode(ArithmeticDecoder& decoder, std::size_t /*size*/) {
  SymbolDecoder symbols(decoder);
  Recipe recipe;
  codeRecipe(symbols, recipe);
  return makeTable(recipe);
}

}  // namespace

// The Silesia file `osdb`: a table of a database benchmark, in the format of MySQL. It can be made
// again from scratch, so only the recipe is coded. See test_table.h.
const FileFormat kFormat{matches, encode, decode};

}  // namespace silpack::osdb
