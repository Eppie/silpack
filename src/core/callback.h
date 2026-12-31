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
  static Result empty(const std::byte*) { throw std::bad_function_call(); }
  Result (*call_)(const std::byte*) = empty;
  alignas(void*) std::byte held_[3 * sizeof(void*)]{};
};

// A synchronous call can borrow a closure, even a noncopyable one. The caller
// keeps it alive until every invocation finishes. Never save this for later.
template <typename Signature>
class FunctionRef;

template <typename Result, typename... Args>
class FunctionRef<Result(Args...)> {
 public:
  FunctionRef() = default;

  template <typename Function>
    requires(!std::same_as<std::remove_cvref_t<Function>, FunctionRef> && std::is_class_v<Function> &&
             std::is_invocable_r_v<Result, const Function&, Args...>)
  FunctionRef(const Function& function)
      : function_(std::addressof(function)), call_([](const void* held, Args... args) -> Result {
          return (*static_cast<const Function*>(held))(std::forward<Args>(args)...);
        }) {}

  explicit operator bool() const { return call_ != nullptr; }
  Result operator()(Args... args) const {
    if (!call_) throw std::bad_function_call();
    return call_(function_, std::forward<Args>(args)...);
  }

 private:
  const void* function_ = nullptr;
  Result (*call_)(const void*, Args...) = nullptr;
};

}  // namespace silpack
