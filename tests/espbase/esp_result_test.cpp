#include "espbase/esp_result.hpp"

#include <gtest/gtest.h>
#include <string>

// Test case structure mirroring the src tree

// 1. Helper functions for the bug reproduction
EspResult<std::string> string_success() {
  return std::string("success");
}

EspResult<std::string> call_string_success() {
  return string_success().log_error("TAG", "foo failed");
}

EspResult<std::string> string_fail() {
  return ESP_FAIL;
}

EspResult<std::string> call_string_fail() {
  return string_fail().log_error("TAG", "expected failure");
}

// 2. Test the specific bug and chaining behaviour
TEST(EspResultTest, BugReproduction_StringSuccess) {
  auto result = call_string_success();
  EXPECT_TRUE(result);
  EXPECT_EQ(*result, "success");
}

TEST(EspResultTest, Chaining_StringFail) {
  auto result = call_string_fail();
  EXPECT_FALSE(result);
  EXPECT_EQ(result.error(), ESP_FAIL);
}

// 3. Test EspResult<void>
TEST(EspResultTest, VoidSuccess) {
  EspResult<void> res;  // default is ESP_OK
  EXPECT_TRUE(res);
  EXPECT_EQ(res.error(), ESP_OK);
}

TEST(EspResultTest, VoidFail) {
  EspResult<void> res(ESP_FAIL);
  EXPECT_FALSE(res);
  EXPECT_EQ(res.error(), ESP_FAIL);
}

TEST(EspResultTest, VoidChaining) {
  EspResult<void> res(ESP_FAIL);
  auto chained = res.log_error("TAG", "void err");
  EXPECT_FALSE(chained);
  EXPECT_EQ(chained.error(), ESP_FAIL);
}

// 4. Test EspResult<T> Basic Operations
TEST(EspResultTest, T_Success) {
  auto res = EspResult<int>::ok(42);
  EXPECT_TRUE(res);
  EXPECT_EQ(res.error(), ESP_OK);
  EXPECT_EQ(*res, 42);

  // Test const access
  const auto const_res = EspResult<int>::ok(100);
  EXPECT_TRUE(const_res);
  EXPECT_EQ(*const_res, 100);
}

struct Dummy {
  std::string value;
};

TEST(EspResultTest, T_ArrowOperator) {
  auto res = EspResult<Dummy>::ok(Dummy{"hello"});
  EXPECT_TRUE(res);
  EXPECT_EQ(res->value, "hello");

  const auto const_res = EspResult<Dummy>::ok(Dummy{"world"});
  EXPECT_TRUE(const_res);
  EXPECT_EQ(const_res->value, "world");
}

// 5. Test EspError
TEST(EspErrorTest, Basic) {
  EspError err1(ESP_FAIL);
  EXPECT_TRUE(err1);
  EXPECT_EQ(static_cast<esp_err_t>(err1), ESP_FAIL);

  EspError err2(ESP_OK);
  EXPECT_FALSE(err2);
  EXPECT_EQ(static_cast<esp_err_t>(err2), ESP_OK);
}

TEST(EspErrorTest, CheckMethods) {
  // Test check(esp_err_t)
  auto err1 = EspError::check(ESP_FAIL);
  EXPECT_TRUE(err1);

  // Test check(EspResult<void>)
  EspResult<void> res_void(ESP_FAIL);
  auto err2 = EspError::check(res_void);
  EXPECT_TRUE(err2);

  // Test check(EspResult<T>&&, T*)
  auto res_int = EspResult<int>::ok(1337);
  int val = 0;
  auto err3 = EspError::check(std::move(res_int), &val);
  EXPECT_FALSE(err3);
  EXPECT_EQ(val, 1337);
}

// 6. Test default construction on ESP_OK
TEST(EspResultTest, DefaultConstructOnOk) {
  // Creating an EspResult<int> with ESP_OK via error constructor should default-construct value_ to
  // 0
  EspResult<int> res(ESP_OK, EspResult<int>::error_tag_t{});
  EXPECT_TRUE(res);
  EXPECT_EQ(res.error(), ESP_OK);
  EXPECT_EQ(*res, 0);

  // Creating an EspResult<std::string> via EspError with ESP_OK should default construct value_ to
  // ""
  EspError ok_err(ESP_OK);
  EspResult<std::string> res_str(ok_err);
  EXPECT_TRUE(res_str);
  EXPECT_EQ(res_str.error(), ESP_OK);
  EXPECT_EQ(*res_str, "");

  // Explicit fail with a default-constructible map to ESP_FAIL.
  EspResult<std::string> badfail = EspResult<std::string>::fail(ESP_OK);
  EXPECT_FALSE(badfail);
  EXPECT_EQ(badfail.error(), ESP_FAIL);
}

struct NonDefaultConstructible {
  std::string value;
  explicit NonDefaultConstructible(std::string v) : value(v) {}
};

TEST(EspResultTest, NonDefaultConstructible) {
  EspResult<NonDefaultConstructible> res = EspResult<NonDefaultConstructible>::fail(ESP_FAIL);
  EXPECT_FALSE(res);
  EXPECT_EQ(res.error(), ESP_FAIL);

  // Construct with ESP_OK, but via `fail`, so converts to ESP_FAIL.
  EspResult<NonDefaultConstructible> badfail = EspResult<NonDefaultConstructible>::fail(ESP_OK);
  EXPECT_FALSE(badfail);
  EXPECT_EQ(badfail.error(), ESP_FAIL);
}

struct MoveOnly {
  int value;
  MoveOnly(int value = 0) : value(value) {}
  MoveOnly(const MoveOnly&) = delete;
  MoveOnly& operator=(const MoveOnly&) = delete;
  MoveOnly(MoveOnly&&) = default;
  MoveOnly& operator=(MoveOnly&&) = default;
};

TEST(EspResultTest, MoveOnlyTypeChaining) {
  // Test lvalue - value can be moved.
  EspResult<MoveOnly> res = EspResult<MoveOnly>::ok(MoveOnly(42));
  EspResult<MoveOnly> err1 = std::move(res).log_error("TAG", "MoveOnly lvalue error");
  EXPECT_EQ(err1.error(), ESP_OK);
  EXPECT_EQ(err1->value, 42);
  EXPECT_TRUE(err1);

  // Test const lvalue - can't move, must strip the value.
  const EspResult<MoveOnly> const_res(ESP_FAIL, EspResult<MoveOnly>::error_tag_t{});
  EspResult<void> err2 = const_res.strip().log_error("TAG", "MoveOnly const lvalue error");
  EXPECT_EQ(err2.error(), ESP_FAIL);

  // Test rvalue (returns EspResult<MoveOnly> because it is move-constructible)
  EspResult<MoveOnly> rvalue_res =
      EspResult<MoveOnly>::fail(ESP_FAIL).log_error("TAG", "MoveOnly rvalue error");
  EXPECT_FALSE(rvalue_res);
  EXPECT_EQ(rvalue_res.error(), ESP_FAIL);
}

// 7. Test log_error/log_warn with ignore parameter and value_or chaining
TEST(EspResultTest, LogErrorAndWarnIgnore) {
  // Error logged when not ignored
  testing::internal::CaptureStdout();
  int v1 = EspResult<int>::fail(ESP_ERR_INVALID_STATE)
               .log_error("TEST", "op failed", ESP_ERR_NOT_FOUND)
               .value_or(7);
  std::string out1 = testing::internal::GetCapturedStdout();
  EXPECT_EQ(v1, 7);
  EXPECT_NE(out1.find("E (TEST) op failed"), std::string::npos);

  // Error suppressed when matching ignore
  testing::internal::CaptureStdout();
  int v2 = EspResult<int>::fail(ESP_ERR_NOT_FOUND)
               .log_error("TEST", "op failed", ESP_ERR_NOT_FOUND)
               .value_or(9);
  std::string out2 = testing::internal::GetCapturedStdout();
  EXPECT_EQ(v2, 9);
  EXPECT_TRUE(out2.empty());

  // log_warn logs W (...) on unexpected error, suppresses on ignored error, silent on ok
  testing::internal::CaptureStdout();
  int v3 = EspResult<int>::fail(ESP_ERR_INVALID_ARG)
               .log_warn("TEST", "read key", ESP_ERR_NOT_FOUND)
               .value_or(11);
  std::string out3 = testing::internal::GetCapturedStdout();
  EXPECT_EQ(v3, 11);
  EXPECT_NE(out3.find("W (TEST) read key"), std::string::npos);

  testing::internal::CaptureStdout();
  int v4 = EspResult<int>::fail(ESP_ERR_NOT_FOUND)
               .log_warn("TEST", "read key", ESP_ERR_NOT_FOUND)
               .value_or(12);
  std::string out4 = testing::internal::GetCapturedStdout();
  EXPECT_EQ(v4, 12);
  EXPECT_TRUE(out4.empty());

  testing::internal::CaptureStdout();
  int v5 = EspResult<int>::ok(99)
               .log_warn("TEST", "read key", ESP_ERR_NOT_FOUND)
               .value_or(12);
  std::string out5 = testing::internal::GetCapturedStdout();
  EXPECT_EQ(v5, 99);
  EXPECT_TRUE(out5.empty());
}

TEST(EspResultTest, VoidLogWarnAndInspectError) {
  testing::internal::CaptureStdout();
  auto ignored = EspResult<void>(ESP_ERR_NOT_FOUND).log_warn("TEST", "missing", ESP_ERR_NOT_FOUND);
  std::string out_ignored = testing::internal::GetCapturedStdout();
  EXPECT_EQ(ignored.error(), ESP_ERR_NOT_FOUND);
  EXPECT_TRUE(out_ignored.empty());

  testing::internal::CaptureStdout();
  auto warned = EspResult<void>(ESP_FAIL).log_warn("TEST", "unexpected", ESP_ERR_NOT_FOUND);
  std::string out_warned = testing::internal::GetCapturedStdout();
  EXPECT_EQ(warned.error(), ESP_FAIL);
  EXPECT_NE(out_warned.find("W (TEST) unexpected"), std::string::npos);

  esp_err_t seen = ESP_OK;
  auto ok_res = EspResult<void>(ESP_OK).inspect_error([&](esp_err_t e) { seen = e; });
  EXPECT_TRUE(ok_res);
  EXPECT_EQ(seen, ESP_OK);

  auto err_res = EspResult<void>(ESP_ERR_TIMEOUT).inspect_error([&](esp_err_t e) { seen = e; });
  EXPECT_FALSE(err_res);
  EXPECT_EQ(seen, ESP_ERR_TIMEOUT);
}

// 8. Test inspect_error and value_or_else
TEST(EspResultTest, InspectError) {
  esp_err_t seen = ESP_OK;
  int ok_val = EspResult<int>::ok(42)
                   .inspect_error([&](esp_err_t e) { seen = e; })
                   .value_or(0);
  EXPECT_EQ(ok_val, 42);
  EXPECT_EQ(seen, ESP_OK);

  int err_val = EspResult<int>::fail(ESP_ERR_NO_MEM)
                    .inspect_error([&](esp_err_t e) { seen = e; })
                    .value_or(123);
  EXPECT_EQ(err_val, 123);
  EXPECT_EQ(seen, ESP_ERR_NO_MEM);

  // Works with move-only types
  MoveOnly moved = EspResult<MoveOnly>::ok(MoveOnly(55))
                       .inspect_error([&](esp_err_t) { FAIL(); })
                       .value_or(MoveOnly(0));
  EXPECT_EQ(moved.value, 55);
}

TEST(EspResultTest, ValueOrElse) {
  // Callback is not invoked on success (lazy evaluation)
  bool called = false;
  int ok_val = EspResult<int>::ok(77).value_or_else([&](esp_err_t) {
    called = true;
    return -1;
  });
  EXPECT_EQ(ok_val, 77);
  EXPECT_FALSE(called);

  // Callback receives the error code on failure
  esp_err_t seen = ESP_OK;
  int err_val = EspResult<int>::fail(ESP_ERR_TIMEOUT).value_or_else([&](esp_err_t e) {
    seen = e;
    return 999;
  });
  EXPECT_EQ(err_val, 999);
  EXPECT_EQ(seen, ESP_ERR_TIMEOUT);

  // Works with move-only types
  MoveOnly fallback = EspResult<MoveOnly>::fail(ESP_FAIL).value_or_else([](esp_err_t) {
    return MoveOnly(88);
  });
  EXPECT_EQ(fallback.value, 88);
}
