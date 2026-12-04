#pragma once

#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <iostream>
#include <mutex>
#include <queue>
#include <thread>
#include <type_traits>

#include "espbase/trampoline.hpp"

struct AppCommand {
  void* arg;
  void (*execute)(void*);
};

template <size_t QueueSize = 128, size_t MaxDelayedTasks = 16>
class MainLoop {
 public:
  MainLoop() {
    worker_ = std::thread([this]() {
      while (true) {
        AppCommand cmd;
        {
          std::unique_lock<std::mutex> lock(mutex_);
          cv_.wait(lock, [this] { return !queue_.empty() || stop_requested_; });

          if (stop_requested_ && queue_.empty()) {
            break;
          }

          cmd = queue_.front();
          queue_.pop();
          busy_ = true;
        }

        if (cmd.execute) {
          is_in_main_loop_ = true;
          cmd.execute(cmd.arg);
          is_in_main_loop_ = false;
        }

        {
          std::lock_guard<std::mutex> lock(mutex_);
          busy_ = false;
        }
        cv_idle_.notify_all();
      }
    });
  }

  ~MainLoop() {
    {
      std::lock_guard<std::mutex> lock(mutex_);
      stop_requested_ = true;
    }
    cv_.notify_all();
    if (worker_.joinable()) {
      worker_.join();
    }
  }

  template <auto MemFn, typename T>
  bool push(T* instance) {
    using ExpectedClass = typename detail::mem_fn_traits<decltype(MemFn)>::class_type;
    static_assert(
        std::is_convertible_v<T*, ExpectedClass*>,
        "Type mismatch: The instance pointer is not compatible with this member function.");

    ExpectedClass* safe_instance = static_cast<ExpectedClass*>(instance);
    return push_func(trampoline<MemFn>(), safe_instance);
  }

  template <auto MemFn, typename T>
  bool push_from_isr(T* instance) {
    return push<MemFn>(instance);
  }

  bool push_func(void (*execute)(void*), void* arg = nullptr) {
    {
      std::lock_guard<std::mutex> lock(mutex_);
      if (queue_.size() >= QueueSize) {
        std::cerr << "[Emulated] MainLoop queue full!" << std::endl;
        return false;
      }
      queue_.push(AppCommand{.arg = arg, .execute = execute});
    }
    cv_.notify_one();
    return true;
  }

  bool push_func_from_isr(void (*execute)(void*), void* arg = nullptr) {
    return push_func(execute, arg);
  }

  template <auto MemFn, typename T>
  bool post_delayed(uint32_t delay_ms, T* instance) {
    using ExpectedClass = typename detail::mem_fn_traits<decltype(MemFn)>::class_type;
    static_assert(
        std::is_convertible_v<T*, ExpectedClass*>,
        "Type mismatch: The instance pointer is not compatible with this member function.");

    ExpectedClass* safe_instance = static_cast<ExpectedClass*>(instance);
    return post_delayed_func(delay_ms, trampoline<MemFn>(), safe_instance);
  }

  template <auto MemFn, typename T>
  bool post_delayed_from_isr(uint32_t delay_ms, T* instance) {
    return post_delayed<MemFn>(delay_ms, instance);
  }

  bool post_delayed_func(uint32_t delay_ms, void (*execute)(void*), void* arg = nullptr) {
    if (delay_ms == 0) return push_func(execute, arg);
    std::thread([this, delay_ms, execute, arg]() {
      std::this_thread::sleep_for(std::chrono::milliseconds(delay_ms));
      push_func(execute, arg);
    }).detach();
    return true;
  }

  bool post_delayed_func_from_isr(uint32_t delay_ms, void (*execute)(void*), void* arg = nullptr) {
    return post_delayed_func(delay_ms, execute, arg);
  }

  void run_forever() {
    if (run_loop_override_) {
      run_loop_override_();
      return;
    }
    std::unique_lock<std::mutex> lock(mutex_);
    cv_.wait(lock, [this] { return stop_requested_; });
  }

  bool is_executing_this_task() const { return is_in_main_loop_; }

  // --- EMULATOR / TEST UTILITIES ---

  // Allows host emulators (e.g., SDL) to run their UI event loop on the main thread
  // when application code calls main_loop.run_forever().
  void set_run_loop(std::function<void()> fn) { run_loop_override_ = std::move(fn); }

  void wait_idle() {
    std::unique_lock<std::mutex> lock(mutex_);
    cv_idle_.wait(lock, [this] { return queue_.empty() && !busy_; });
  }

 private:
  std::queue<AppCommand> queue_;
  std::mutex mutex_;
  std::condition_variable cv_;
  std::condition_variable cv_idle_;
  std::thread worker_;
  std::function<void()> run_loop_override_;
  bool busy_ = false;
  bool stop_requested_ = false;
  inline static thread_local bool is_in_main_loop_ = false;
};

inline MainLoop main_loop;
