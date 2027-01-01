#pragma once

#include <cstdio>
#include <cstdlib>
#include <stdexcept>
#include <type_traits>

namespace silpack {

#if !defined(__cpp_exceptions)
// The standalone small executable runs one job. A worker can report a fatal
// error directly, without unwinding or waiting for other workers to finish.
[[noreturn, gnu::noinline]] inline void endWith(const char* message) {
  std::fprintf(stderr, "silpack: %s\n", message);
  std::fflush(stderr);
  std::_Exit(1);
}
#endif

// Preserve the original exception types in the library and test builds.
template <typename Error = std::runtime_error, typename... Args>
[[noreturn, gnu::always_inline]] inline void fail(const Args&... args) {
#if defined(__cpp_exceptions)
  throw Error(args...);
#else
  if constexpr (sizeof...(Args) == 1 && (std::is_convertible_v<const Args&, const char*> && ...))
    endWith(args...);  // Literal diagnostics need no temporary exception object.
  else
    endWith(Error(args...).what());
#endif
}

}  // namespace silpack
