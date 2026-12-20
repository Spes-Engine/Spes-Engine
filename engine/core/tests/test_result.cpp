#include <doctest.h>

#include <memory>
#include <ostream>
#include <string_view>

#include "spes/core/result.h"

using namespace spes;

namespace {

Result<int> parsePositive(int input) {
    if (input <= 0) {
        return makeError(ErrorCode::InvalidArgument, "input must be positive");
    }
    return input * 2;
}

Result<void> checkEven(int input) {
    if (input % 2 != 0) {
        return makeError(ErrorCode::OutOfRange, "odd");
    }
    return {};
}

}  // namespace

TEST_CASE("a successful Result holds its value") {
    const Result<int> result = parsePositive(21);
    REQUIRE(result);
    CHECK(result.hasValue());
    CHECK(result.value() == 42);
    CHECK(result.valueOr(-1) == 42);
}

TEST_CASE("a failed Result holds an error") {
    const Result<int> result = parsePositive(-3);
    REQUIRE_FALSE(result);
    CHECK_FALSE(result.hasValue());
    CHECK(result.error().code == ErrorCode::InvalidArgument);
    CHECK(std::string_view(result.error().message) == "input must be positive");
    CHECK(result.valueOr(-1) == -1);
}

TEST_CASE("Result<void> reports success and failure") {
    const Result<void> ok = checkEven(4);
    CHECK(ok);
    CHECK(ok.hasValue());

    const Result<void> bad = checkEven(3);
    REQUIRE_FALSE(bad);
    CHECK(bad.error().code == ErrorCode::OutOfRange);
}

TEST_CASE("Result supports move-only values") {
    Result<std::unique_ptr<int>> result(std::make_unique<int>(7));
    REQUIRE(result);
    CHECK(*result.value() == 7);

    std::unique_ptr<int> taken = std::move(result.value());
    CHECK(*taken == 7);
}

TEST_CASE("error code names") {
    CHECK(std::string_view(errorCodeName(ErrorCode::NotFound)) == "NotFound");
    CHECK(std::string_view(errorCodeName(ErrorCode::OutOfMemory)) == "OutOfMemory");
    CHECK(std::string_view(errorCodeName(ErrorCode::OutOfDate)) == "OutOfDate");
    CHECK(std::string_view(errorCodeName(ErrorCode::Unknown)) == "Unknown");
}

TEST_CASE("errors are cheap to copy") {
    static_assert(std::is_trivially_copyable_v<Error>);
    const Error original = makeError(ErrorCode::IoError, "disk");
    const Error copy = original;
    CHECK(copy.code == ErrorCode::IoError);
    CHECK(copy.message == original.message);
}
