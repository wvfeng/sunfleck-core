#pragma once

#include <sunfleck/ui.hpp>
#include <compare>
#include <type_traits>

namespace sunfleck {

// A finite decimal128 value. All conversions and operations share the C ABI's
// policies. In particular, there is no binary floating-point constructor.
class decimal {
    ui_decimal value_{};

    using Operation = ui_result (*)(const ui_decimal*, const ui_decimal*, ui_decimal*);
    static decimal calculate(decimal a, decimal b, Operation operation)
    {
        decimal result;
        detail::check(operation(&a.value_, &b.value_, &result.value_));
        return result;
    }

public:
    decimal() = default;

    template<std::integral T>
        requires (!std::same_as<T, bool> && sizeof(T) <= sizeof(uint64_t))
    decimal(T number)
    {
        if constexpr (std::is_signed_v<T>) {
            detail::check(ui_decimal_from_int(static_cast<int64_t>(number), &value_));
        } else {
            detail::check(ui_decimal_from_uint(static_cast<uint64_t>(number), &value_));
        }
    }

    explicit decimal(const char* text) { detail::check(ui_decimal_parse(text, &value_)); }
    explicit decimal(std::string_view text)
    {
        if (text.find('\0') != text.npos) throw Error(UI_ERROR_INVALID_ARGUMENT);
        detail::check(ui_decimal_parse(std::string(text).c_str(), &value_));
    }
    explicit decimal(ui_decimal value) : value_(value)
    {
        int order{};
        detail::check(ui_decimal_compare(&value_, &value_, &order));
    }
    ui_decimal nativeValue() const noexcept { return value_; }

    std::string toString() const
    {
        char text[UI_DECIMAL_TEXT_CAPACITY];
        detail::check(ui_decimal_format(&value_, text, sizeof(text), nullptr));
        return text;
    }
    int64_t toInt() const
    {
        int64_t result{};
        detail::check(ui_decimal_to_int(&value_, &result));
        return result;
    }
    uint64_t toUInt() const
    {
        uint64_t result{};
        detail::check(ui_decimal_to_uint(&value_, &result));
        return result;
    }
    decimal round(int32_t places, ui_decimal_rounding mode = UI_DECIMAL_HALF_EVEN) const
    {
        decimal result;
        detail::check(ui_decimal_round(&value_, places, mode, &result.value_));
        return result;
    }

    friend std::strong_ordering operator<=>(decimal a, decimal b)
    {
        int order{};
        detail::check(ui_decimal_compare(&a.value_, &b.value_, &order));
        return order <=> 0;
    }
    friend bool operator==(decimal a, decimal b) { return (a <=> b) == 0; }
    friend decimal operator+(decimal a, decimal b) { return calculate(a, b, ui_decimal_add); }
    friend decimal operator-(decimal a, decimal b) { return calculate(a, b, ui_decimal_sub); }
    friend decimal operator*(decimal a, decimal b) { return calculate(a, b, ui_decimal_mul); }
    friend decimal operator/(decimal a, decimal b) { return calculate(a, b, ui_decimal_div); }
    decimal operator-() const { return decimal{} - *this; }
    decimal& operator+=(decimal other) { return *this = *this + other; }
    decimal& operator-=(decimal other) { return *this = *this - other; }
    decimal& operator*=(decimal other) { return *this = *this * other; }
    decimal& operator/=(decimal other) { return *this = *this / other; }

    // Exact operations throw Error(UI_ERROR_DECIMAL_INEXACT) when rounding
    // would be necessary. Ordinary operators use round-to-nearest, ties-to-even.
    decimal addExact(decimal other) const { return calculate(*this, other, ui_decimal_add_exact); }
    decimal subExact(decimal other) const { return calculate(*this, other, ui_decimal_sub_exact); }
    decimal mulExact(decimal other) const { return calculate(*this, other, ui_decimal_mul_exact); }
    decimal divExact(decimal other) const { return calculate(*this, other, ui_decimal_div_exact); }
};
static_assert(sizeof(decimal) == 16 && std::is_trivially_copyable_v<decimal>);

namespace literals {
// The raw overload sees the spelling of a numeric literal, before conversion
// to a native floating-point type.
inline decimal operator""_dec(const char* text) { return decimal(text); }
inline decimal operator""_dec(const char* text, size_t size) { return decimal(std::string_view(text, size)); }
}
}
