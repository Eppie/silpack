#pragma once

#include <cstddef>

#if defined(SILPACK_SME) && defined(__APPLE__) && defined(__aarch64__) && \
    defined(__apple_build_version__) && __clang_major__ >= 17 && __has_include(<arm_sme.h>)
#define SILPACK_APPLE_SME 1
#include <arm_sme.h>
#include <sys/sysctl.h>

namespace silpack::sme {

// Streaming mode is confined to these functions. The rest of the program
// can run on machines with no SME support.
__attribute__((target("sme"))) inline bool sixteenLanes() { return svcntsw() == 16; }

inline bool hasMatrixInstructions() {
  int supported = 0;
  std::size_t length = sizeof(supported);
  return sysctlbyname("hw.optional.arm.SME_F32F32", &supported, &length, nullptr, 0) == 0 && supported != 0 &&
         sixteenLanes();
}

inline const bool kUseMatrices = hasMatrixInstructions();

}  // namespace silpack::sme
#endif
