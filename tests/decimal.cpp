#include <sunfleck/decimal.hpp>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <type_traits>

using sunfleck::decimal;
#define CHECK(condition) do { if (!(condition)) { std::fprintf(stderr, "decimal:%d: %s\n", __LINE__, #condition); std::exit(1); } } while (0)

static_assert(sizeof(ui_decimal) == 16 && offsetof(ui_decimal, high) == 0 && offsetof(ui_decimal, low) == 8);
static_assert(std::is_standard_layout_v<decimal> && std::is_trivially_copyable_v<decimal>);
static_assert(UI_API_VERSION == 5 && UI_ERROR_VERSION_MISMATCH == 10 && UI_VALUE_ENUM == 13);
static_assert(sizeof(void*) != 8 || (sizeof(ui_binding_value) == 40 && offsetof(ui_binding_value, string) == 24));

static void text()
{
    struct Example { const char* input; const char* canonical; };
    for (const auto& [input, canonical] : std::initializer_list<Example>{
        {"-0.000", "0"}, {"+00001.23000e1", "12.3"}, {"10.", "10"}, {".0020", "0.002"},
        {"-1e-6176", "-1e-6176"}, {"1e6144", "1e6144"},
        {"1000000000000000000000000000000000000000000e-42", "1"},
        {"1234567890123456789012345678901234", "1234567890123456789012345678901234"},
        {"9.999999999999999999999999999999999e6144", "9.999999999999999999999999999999999e6144"},
        {"-1.234567890123456789012345678901234e-6", "-0.000001234567890123456789012345678901234"}
    }) {
        ui_decimal native{};
        CHECK(ui_decimal_parse(input, &native) == UI_OK);
        size_t required{};
        CHECK(ui_decimal_format(&native, nullptr, 0, &required) == UI_OK);
        CHECK(required == std::strlen(canonical) + 1 && required <= UI_DECIMAL_TEXT_CAPACITY);
        char buffer[UI_DECIMAL_TEXT_CAPACITY] = "keep";
        CHECK(ui_decimal_format(&native, buffer, required - 1, &required) == UI_ERROR_BUFFER_TOO_SMALL);
        CHECK(!std::strcmp(buffer, "keep"));
        CHECK(ui_decimal_format(&native, buffer, required, nullptr) == UI_OK);
        CHECK(!std::strcmp(buffer, canonical));
        CHECK(decimal(native) == decimal(input) && decimal(buffer).toString() == canonical);
    }
    const auto one = decimal(1).nativeValue();
    CHECK(one.high == UINT64_C(0x3040000000000000) && one.low == 1);
    CHECK(decimal(ui_decimal{0, 1}) == decimal("1e-6176"));
    CHECK(decimal(ui_decimal{UINT64_C(0x8000000000000000), 0}) == decimal{});
    const decimal zero(ui_decimal{UINT64_C(0xb040000000000000), 0});
    CHECK(zero.toString() == "0" && zero > -1 && zero < 1);
    CHECK(decimal(ui_decimal{UINT64_C(0x303e000000000000), 10}) == 1);
    struct Error { const char* text; ui_result error; };
    for (const auto& [input, error] : std::initializer_list<Error>{
        {nullptr, UI_ERROR_INVALID_ARGUMENT}, {"", UI_ERROR_INVALID_ARGUMENT}, {".", UI_ERROR_INVALID_ARGUMENT},
        {"--0", UI_ERROR_INVALID_ARGUMENT}, {"1..5", UI_ERROR_INVALID_ARGUMENT}, {"1,234", UI_ERROR_INVALID_ARGUMENT},
        {"1e+", UI_ERROR_INVALID_ARGUMENT}, {"NaN", UI_ERROR_INVALID_ARGUMENT}, {"-inf", UI_ERROR_INVALID_ARGUMENT},
        {" 1", UI_ERROR_INVALID_ARGUMENT}, {"1 ", UI_ERROR_INVALID_ARGUMENT},
        {"1e999999999999999999999999999", UI_ERROR_DECIMAL_OVERFLOW}, {"1e6145", UI_ERROR_DECIMAL_OVERFLOW},
        {"1e-6177", UI_ERROR_DECIMAL_UNDERFLOW}, {"1.1e-6176", UI_ERROR_DECIMAL_INEXACT},
        {"12345678901234567890123456789012345", UI_ERROR_DECIMAL_INEXACT}
    }) {
        auto output = one;
        CHECK(ui_decimal_parse(input, &output) == error);
        CHECK(output.high == one.high && output.low == one.low);
    }
    for (uint64_t high : {UINT64_C(0x7c00000000000000), UINT64_C(0x7800000000000000),
                           UINT64_C(0x6000000000000000), UINT64_C(0x0001ffffffffffff)}) {
        const ui_decimal invalid{high, 0};
        char buffer[UI_DECIMAL_TEXT_CAPACITY] = "keep";
        int order = 42;
        CHECK(ui_decimal_format(&invalid, buffer, sizeof(buffer), nullptr) == UI_ERROR_INVALID_ARGUMENT);
        CHECK(ui_decimal_compare(&one, &invalid, &order) == UI_ERROR_INVALID_ARGUMENT);
        CHECK(!std::strcmp(buffer, "keep") && order == 42);
    }
}

static void arithmetic()
{
    using Operation = ui_result (*)(const ui_decimal*,const ui_decimal*,ui_decimal*);
    struct Example { Operation operation; const char* a; const char* b; const char* result; };
    for (const auto& [operation, a, b, expected] : std::initializer_list<Example>{
        {ui_decimal_add_exact, "0.1", "0.2", "0.3"},
        {ui_decimal_sub_exact, "1e34", "1", "9999999999999999999999999999999999"},
        {ui_decimal_mul_exact, "2.50", "-0.4", "-1"},
        {ui_decimal_mul_exact, "2e-6176", "0.5", "1e-6176"},
        {ui_decimal_div_exact, "-1", "8", "-0.125"},
        {ui_decimal_div, "1", "3", "0.3333333333333333333333333333333333"},
        {ui_decimal_div, "2", "3", "0.6666666666666666666666666666666667"},
        {ui_decimal_div, "5e-6176", "2", "2e-6176"},
        {ui_decimal_mul, "3e-6176", "0.5", "2e-6176"},
        {ui_decimal_add, "1e6144", "1e-6176", "1e6144"},
        {ui_decimal_sub, "1", "1e-35", "1"},
        {ui_decimal_mul, "1e3072", "1e3072", "1e6144"}
    }) {
        auto left = decimal(a).nativeValue();
        auto right = decimal(b).nativeValue();
        CHECK(operation(&left, &right, &left) == UI_OK);
        CHECK(decimal(left) == decimal(expected));
    }
    struct Failure { Operation operation; const char* a; const char* b; ui_result status; };
    for (const auto& [operation, a, b, status] : std::initializer_list<Failure>{
        {ui_decimal_div, "1", "0", UI_ERROR_DIVIDE_BY_ZERO},
        {ui_decimal_div_exact, "1", "3", UI_ERROR_DECIMAL_INEXACT},
        {ui_decimal_mul_exact, "1e6144", "10", UI_ERROR_DECIMAL_OVERFLOW},
        {ui_decimal_div_exact, "1e6144", "3e-6176", UI_ERROR_DECIMAL_OVERFLOW},
        {ui_decimal_mul, "1e-6176", "0.5", UI_ERROR_DECIMAL_UNDERFLOW},
        {ui_decimal_sub_exact, "1", "1e-35", UI_ERROR_DECIMAL_INEXACT},
        {ui_decimal_add_exact, "1e34", "1", UI_ERROR_DECIMAL_INEXACT},
        {ui_decimal_mul_exact, "9999999999999999999999999999999999", "2", UI_ERROR_DECIMAL_INEXACT}
    }) {
        const auto x = decimal(a).nativeValue();
        auto y = decimal(b).nativeValue();
        CHECK(operation(&x, &y, &y) == status);
        CHECK(decimal(y) == decimal(b));
    }
}

int main()
{
    text();
    arithmetic();
    CHECK(decimal(INT64_MIN).toInt() == INT64_MIN);
    CHECK(decimal(UINT64_MAX).toUInt() == UINT64_MAX);
    auto large = decimal("18446744073709551616").nativeValue();
    uint64_t unchanged = 12;
    CHECK(ui_decimal_to_uint(&large, &unchanged) == UI_ERROR_DECIMAL_OVERFLOW && unchanged == 12);
    int64_t integral = 12;
    auto fraction = decimal("0.9").nativeValue();
    CHECK(ui_decimal_to_int(&fraction, &integral) == UI_ERROR_DECIMAL_INEXACT && integral == 12);
    CHECK(decimal("-2.5").round(0) == -2 && decimal("3.5").round(0) == 4);
    CHECK(decimal("-2.5").round(0, UI_DECIMAL_HALF_UP) == -3);
    CHECK(decimal("-2.9").round(0, UI_DECIMAL_TOWARD_ZERO) == -2);
    CHECK(decimal("-1e-100").round(0, UI_DECIMAL_FLOOR) == -1);
    CHECK(decimal("2.001").round(2, UI_DECIMAL_CEILING) == decimal("2.01"));
    CHECK(decimal(250).round(-2) == 200 && decimal(350).round(-2) == 400);
    CHECK(decimal(5).round(INT32_MIN) == 0 && decimal(5).round(INT32_MAX) == 5);
}
