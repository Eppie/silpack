#pragma once

#include "core/bytes.h"
#include "core/symbols/symbol_coder.h"

namespace tests {

// A fresh arithmetic stream for each symbol-level test.
template <typename Write>
silpack::Bytes encodeSymbols(Write write) {
  silpack::Bytes payload;
  silpack::ArithmeticEncoder encoder(payload);
  silpack::SymbolEncoder writer(encoder);
  write(writer);
  encoder.finish();
  return payload;
}

template <typename Read>
auto decodeSymbols(silpack::ByteView payload, Read read) {
  silpack::ArithmeticDecoder decoder(payload);
  silpack::SymbolDecoder reader(decoder);
  return read(reader);
}

}  // namespace tests
