#pragma once

#include "core/bytes.h"

namespace tests {

// Record every result, so a failure never prevents later checks from running.
class Suite {
 public:
  void check(bool passed, const char* name);
  void roundTrip(const char* name, const silpack::Bytes& data);
  bool passed() const { return passed_; }

 private:
  bool passed_ = true;
};

// Component tests also run under --fast.
void testContainers(Suite& suite);
void testModels(Suite& suite);
void testExecutables(Suite& suite);
void testText(Suite& suite);
void testParallel(Suite& suite);
void testProgress(Suite& suite);
void testGif(Suite& suite);
void testValidation(Suite& suite);
void testFormats(Suite& suite);

// Small fixtures that exercise the complete compressor and decompressor.
void roundTripText(Suite& suite);
void roundTripFormats(Suite& suite);

}  // namespace tests
