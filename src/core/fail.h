#pragma once

#include <cstdio>
#include <cstdlib>
#include <new>
#include <stdexcept>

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

// Keep the argument types intact, including the bounds of string literals.
template <typename Error = std::runtime_error, typename... Args>
[[noreturn, gnu::always_inline]] inline void fail(const Args&... args) {
#if defined(__cpp_exceptions)
  throw Error(args...);
#else
  endWith(args...);
#endif
}

// A few exceptions take error codes or no arguments. Supply the diagnostic
// directly so the standalone CLI need not construct them to print what().
template <typename Error, typename... Args>
[[noreturn, gnu::always_inline]] inline void failAs([[maybe_unused]] const char* message,
                                                   [[maybe_unused]] const Args&... args) {
#if defined(__cpp_exceptions)
  fail<Error>(args...);
#else
  endWith(message);
#endif
}

[[noreturn, gnu::always_inline]] inline void allocationFailed() { failAs<std::bad_alloc>("std::bad_alloc"); }

}  // namespace silpack
