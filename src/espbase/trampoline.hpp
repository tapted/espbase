#pragma once

#include <concepts>
#include <esp_attr.h>
#include <utility>

namespace detail {

template <typename T>
struct mem_fn_traits {
  static constexpr bool is_member_fn = false;
};

template <typename R, typename C, typename... Args>
struct mem_fn_traits<R (C::*)(Args...)> {
  static constexpr bool is_member_fn = true;
  using class_type = C;
  using expected_ptr = C*;
  using return_type = R;
  using c_func_type = R (*)(void*, Args...);

  template <auto MemFn>
  static R invoke(void* ptr, Args... args) {
    return (static_cast<expected_ptr>(ptr)->*MemFn)(std::forward<Args>(args)...);
  }

  template <auto MemFn>
  static R IRAM_ATTR invoke_iram(void* ptr, Args... args) {
    return (static_cast<expected_ptr>(ptr)->*MemFn)(std::forward<Args>(args)...);
  }
};

template <typename R, typename C, typename... Args>
struct mem_fn_traits<R (C::*)(Args...) const> {
  static constexpr bool is_member_fn = true;
  using class_type = C;
  using expected_ptr = const C*;
  using return_type = R;
  using c_func_type = R (*)(void*, Args...);

  template <auto MemFn>
  static R invoke(void* ptr, Args... args) {
    return (static_cast<expected_ptr>(ptr)->*MemFn)(std::forward<Args>(args)...);
  }

  template <auto MemFn>
  static R IRAM_ATTR invoke_iram(void* ptr, Args... args) {
    return (static_cast<expected_ptr>(ptr)->*MemFn)(std::forward<Args>(args)...);
  }
};

template <typename R, typename C, typename... Args>
struct mem_fn_traits<R (C::*)(Args...) noexcept> : mem_fn_traits<R (C::*)(Args...)> {};

template <typename R, typename C, typename... Args>
struct mem_fn_traits<R (C::*)(Args...) const noexcept> : mem_fn_traits<R (C::*)(Args...) const> {};

template <typename MemFnT, typename T>
concept MemberCallbackFor =
    mem_fn_traits<MemFnT>::is_member_fn &&
    std::convertible_to<T*, typename mem_fn_traits<MemFnT>::expected_ptr>;

// Safely adjusts `instance` to the member function's declaring class (handling multiple
// inheritance) before erasing to `void*`.
template <auto MemFn, typename T>
  requires MemberCallbackFor<decltype(MemFn), T>
constexpr void* erase_member_ptr(T* instance) noexcept {
  using ExpectedPtr = typename mem_fn_traits<decltype(MemFn)>::expected_ptr;
  ExpectedPtr safe_instance = static_cast<ExpectedPtr>(instance);
  return const_cast<void*>(static_cast<const void*>(safe_instance));
}

}  // namespace detail

/**
 * @brief Generates a zero-allocation C-style function pointer from a C++ member function.
 *
 * @tparam MemFn The member function pointer (e.g., &MyClass::my_method)
 * @return A C-style function pointer compatible with the member function's arguments.
 * @example `{ .callback = trampoline<&MyClass::my_method>(), .user_ctx = this }`
 */
template <auto MemFn>
  requires detail::mem_fn_traits<decltype(MemFn)>::is_member_fn
constexpr typename detail::mem_fn_traits<decltype(MemFn)>::c_func_type trampoline() noexcept {
  return &detail::mem_fn_traits<decltype(MemFn)>::template invoke<MemFn>;
}

/**
 * @brief IRAM-resident variant of trampoline<MemFn>() for ISR callbacks (e.g., GPIO ISRs).
 * Target member functions should also be marked IRAM_ATTR if ESP_INTR_FLAG_IRAM is used.
 */
template <auto MemFn>
  requires detail::mem_fn_traits<decltype(MemFn)>::is_member_fn
constexpr typename detail::mem_fn_traits<decltype(MemFn)>::c_func_type iram_trampoline() noexcept {
  return &detail::mem_fn_traits<decltype(MemFn)>::template invoke_iram<MemFn>;
}
