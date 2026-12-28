#include "files/all_formats.h"

#include <stdexcept>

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
  for (std::size_t i = 0; i < recipe.addressLengths.size(); ++i) {
    auto& length = recipe.addressLengths[i];
    const std::int64_t longest = i == 0 ? kFirstAddress.size() : kMaxAddress;
    const auto delta = growth.code(coder, length - last);
    if (delta < -last || delta > longest - last) throw std::runtime_error("invalid OSDB address length");
    last += delta;
    length = static_cast<std::uint8_t>(last);
  }
}

bool tryEncode(ByteView input, ArithmeticEncoder& encoder) {
  auto recipe = findRecipe(input);
  if (!recipe) return false;
  SymbolEncoder symbols(encoder);
  codeRecipe(symbols, *recipe);
  return true;
}

Bytes decode(ArithmeticDecoder& decoder, std::size_t size) {
  SymbolDecoder symbols(decoder);
  Recipe recipe;
  codeRecipe(symbols, recipe);
  return makeTable(recipe, size);
}

}  // namespace

// The Silesia file `osdb`: a table of a database benchmark, in the format of MySQL. It can be made
// again from scratch, so only the recipe is coded. See test_table.h.
const FileFormat kFormat{tryEncode, decode};

}  // namespace silpack::osdb
