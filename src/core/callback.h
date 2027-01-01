#pragma once

#include <array>
#include <bit>
#include <concepts>
#include <cstddef>
#include <cstring>
#include <functional>
#include <memory>
#include <type_traits>
#include <utility>

#include "core/fail.h"

namespace silpack {

// Contexts own small, trivially copyable closures. Their captures are typically
// pointers to a model or its inputs, which must live as long as the context.
template <typename Result>
class Callback {
 public:
  Callback() = default;

  template <typename Function>
    requires(!std::same_as<std::remove_cvref_t<Function>, Callback> &&
             std::is_invocable_r_v<Result, const Function&>)
  Callback(Function function) {
    static_assert(std::is_trivially_copyable_v<Function>);
    static_assert(sizeof(Function) <= sizeof(held_));
    if constexpr (std::is_pointer_v<Function>) {
      if (!function) return;
    }
    std::memcpy(held_, std::addressof(function), sizeof(Function));
    call_ = [](const std::byte* held) -> Result {
      // Restore the exact type even when the underlying byte array was copied.
      std::array<std::byte, sizeof(Function)> bytes;
      std::memcpy(bytes.data(), held, bytes.size());
      const auto function = std::bit_cast<Function>(bytes);
      return function();
    };
  }

  Result operator()() const { return call_(held_); }

 private:
  static Result empty(const std::byte*) { failAs<std::bad_function_call>("empty callback"); }
  Result (*call_)(const std::byte*) = empty;
  alignas(void*) std::byte held_[3 * sizeof(void*)]{};
};

// A synchronous call can borrow a closure, even a noncopyable one. The caller
// keeps it alive until every invocation finishes. Never save this for later.
template <typename Signature>
class FunctionRef;

template <typename Result, typename... Args>
class FunctionRef<Result(Args...)> {
  using Pointer = Result (*)(Args...);
  union Target {
    const void* object;
    Pointer function;
  };

 public:
  FunctionRef() = default;
  // Copy an actual function pointer. Borrowing its address would also
  // require the variable containing the pointer to outlive this view.
  FunctionRef(Pointer function) : target_{.function = function} {
    if (function) {
      call_ = [](Target target, Args... args) -> Result {
        return target.function(std::forward<Args>(args)...);
      };
    }
  }

  template <typename Function>
    requires(!std::same_as<std::remove_cvref_t<Function>, FunctionRef> && std::is_class_v<Function> &&
             std::is_invocable_r_v<Result, const Function&, Args...>)
  FunctionRef(const Function& function)
      : target_{.object = std::addressof(function)}, call_([](Target target, Args... args) -> Result {
          return (*static_cast<const Function*>(target.object))(std::forward<Args>(args)...);
        }) {}

  explicit operator bool() const { return call_ != nullptr; }
  Result operator()(Args... args) const {
    if (!call_) failAs<std::bad_function_call>("empty callback");
    return call_(target_, std::forward<Args>(args)...);
  }

 private:
  Target target_{};
  Result (*call_)(Target, Args...) = nullptr;
};

}  // namespace silpack
