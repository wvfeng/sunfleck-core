#include <sunfleck/ui.h>
#include <boost/decimal/bid_conversion.hpp>
#include <boost/decimal/uint128_t.hpp>
#include <algorithm>
#include <charconv>
#include <cstring>
#include <limits>
#include <type_traits>

namespace {
using Decimal = boost::decimal::decimal128_t;
using UInt = boost::decimal::uint128_t;
using boost::decimal::from_bid_d128;
using boost::decimal::to_bid_d128;

constexpr int precision = 34;
constexpr int bias = 6176;
constexpr int min_exp = -bias, max_exp = 6111;
constexpr uint64_t sign_bit = UINT64_C(1) << 63;
constexpr uint64_t coefficient_mask = (UINT64_C(1) << 49) - 1;
constexpr UInt power10(unsigned n) noexcept
{
    UInt value = 1;
    while (n--) value *= 10u;
    return value;
}
constexpr UInt limit = power10(precision);
static_assert(sizeof(ui_decimal) == 16 && std::numeric_limits<Decimal>::digits10 == precision);

// A finite BID coefficient fits in 113 bits. The steering-bit encodings
// cannot describe a canonical decimal128 coefficient. Never reinterpret a
// C++ object's storage, even on machines with native 128-bit integers.
struct Parts {
    UInt coefficient{};
    int exponent{};
    bool negative{};

    void normalize() noexcept
    {
        if (!coefficient) {
            *this = {};
            return;
        }
        while (coefficient % 10u == 0u) {
            coefficient /= 10u;
            ++exponent;
        }
    }
};

bool unpack(const ui_decimal* value, Parts& parts) noexcept
{
    if (!value || (value->high & (UINT64_C(3) << 61)) == (UINT64_C(3) << 61)) return false;
    parts = {UInt{value->high & coefficient_mask, value->low},
             static_cast<int>((value->high & ~sign_bit) >> 49) - bias, (value->high & sign_bit) != 0};
    if (parts.coefficient >= limit) return false;
    parts.normalize();
    return true;
}

ui_decimal bits(Decimal value) noexcept
{
    const auto encoded = to_bid_d128(value);
    return {encoded.high, encoded.low};
}

ui_result pack(Parts parts, ui_decimal* out) noexcept
{
    if (!parts.coefficient) { *out = {}; return UI_OK; }
    parts.normalize();
    while (parts.exponent > max_exp && parts.coefficient < limit / 10u) {
        parts.coefficient *= 10u;
        --parts.exponent;
    }
    if (parts.exponent > max_exp) return UI_ERROR_DECIMAL_OVERFLOW;
    if (parts.exponent < min_exp) return UI_ERROR_DECIMAL_UNDERFLOW;
    const Decimal magnitude{parts.coefficient, parts.exponent};
    *out = bits(parts.negative ? -magnitude : magnitude);
    return UI_OK;
}

bool digit(char c) noexcept { return c >= '0' && c <= '9'; }

// Keep only the first 34 significant digits. Counting discarded zeroes
// separately allows exact inputs of any length, without allocating or
// accepting a rounded result from a floating-point parser.
ui_result parse(const char* text, ui_decimal* out) noexcept
{
    if (!text || !out) return UI_ERROR_INVALID_ARGUMENT;
    Parts parts{};
    parts.negative = *text == '-';
    if (*text == '-' || *text == '+') ++text;
    bool point = false, any = false;
    int64_t fractional = 0, digits = 0, significant = 0;
    while (digit(*text) || (*text == '.' && !point)) {
        if (*text == '.') { ++text; point = true; continue; }
        any = true;
        fractional += point;
        const unsigned d = static_cast<unsigned>(*text++ - '0');
        if (!digits && !d) continue;
        ++digits;
        if (d) significant = digits;
        if (digits <= precision) parts.coefficient = parts.coefficient * 10u + d;
    }
    if (!any) return UI_ERROR_INVALID_ARGUMENT;
    int64_t exponent = 0;
    if (*text == 'e' || *text == 'E') {
        ++text;
        const bool negative = *text == '-';
        if (*text == '-' || *text == '+') ++text;
        if (!digit(*text)) return UI_ERROR_INVALID_ARGUMENT;
        while (digit(*text)) {
            // Leave headroom to offset the decimal point after scanning.
            if (exponent < INT64_MAX / 100) exponent = exponent * 10 + (*text - '0');
            ++text;
        }
        if (negative) exponent = -exponent;
    }
    if (*text) return UI_ERROR_INVALID_ARGUMENT;
    if (!digits) { *out = {}; return UI_OK; }
    const int64_t adjusted = exponent - fractional + digits - 1;
    if (adjusted > max_exp + precision - 1) return UI_ERROR_DECIMAL_OVERFLOW;
    if (adjusted < min_exp) return UI_ERROR_DECIMAL_UNDERFLOW;
    if (significant > precision || adjusted - significant + 1 < min_exp) return UI_ERROR_DECIMAL_INEXACT;
    parts.exponent = static_cast<int>(adjusted + 1 - (std::min)(digits, int64_t{precision}));
    return pack(parts, out);
}

// At most 34 digits, a sign, point, 'e', exponent sign and four exponent digits.
size_t format(Parts value, char* text) noexcept
{
    char digits[precision];
    char* first = digits + precision;
    do {
        *--first = static_cast<char>('0' + static_cast<unsigned>(value.coefficient % 10u));
        value.coefficient /= 10u;
    } while (value.coefficient);
    const int count = static_cast<int>(digits + precision - first);
    const int point = count + value.exponent;
    char* p = text;
    if (value.negative) *p++ = '-';
    if (point > precision || point <= -6) {
        *p++ = *first;
        if (count > 1) {
            *p++ = '.';
            p = std::copy_n(first + 1, count - 1, p);
        }
        *p++ = 'e';
        p = std::to_chars(p, text + UI_DECIMAL_TEXT_CAPACITY - 1, point - 1).ptr;
    } else if (point <= 0) {
        *p++ = '0';
        *p++ = '.';
        p = std::fill_n(p, -point, '0');
        p = std::copy_n(first, count, p);
    } else {
        p = std::copy_n(first, (std::min)(point, count), p);
        if (point < count) {
            *p++ = '.';
            p = std::copy_n(first + point, count - point, p);
        } else p = std::fill_n(p, point - count, '0');
    }
    *p++ = '\0';
    return static_cast<size_t>(p - text);
}

template<class T>
ui_result to_integer(const ui_decimal* value, T* out) noexcept
{
    Parts parts{};
    if (!out || !unpack(value, parts)) return UI_ERROR_INVALID_ARGUMENT;
    if (parts.exponent < 0) return UI_ERROR_DECIMAL_INEXACT;
    if (parts.negative && std::is_unsigned_v<T>) return UI_ERROR_DECIMAL_OVERFLOW;
    const UInt maximum = UInt{(std::numeric_limits<T>::max)()} + unsigned(parts.negative);
    if (parts.exponent > 19 || parts.coefficient > maximum) return UI_ERROR_DECIMAL_OVERFLOW;
    const UInt integer = parts.coefficient * power10(parts.exponent);
    if (integer > maximum) return UI_ERROR_DECIMAL_OVERFLOW;
    if constexpr (std::is_signed_v<T>) {
        if (parts.negative) {
            *out = integer == maximum ? (std::numeric_limits<T>::min)() : -static_cast<T>(integer);
            return UI_OK;
        }
    }
    *out = static_cast<T>(integer);
    return UI_OK;
}

bool increment(UInt quotient, UInt remainder, UInt divisor, bool negative, ui_decimal_rounding mode) noexcept
{
    if (!remainder) return false;
    switch (mode) {
    case UI_DECIMAL_HALF_EVEN:
        return remainder * 2u > divisor || (remainder * 2u == divisor && (quotient.low & 1));
    case UI_DECIMAL_HALF_UP: return remainder * 2u >= divisor;
    case UI_DECIMAL_FLOOR: return negative;
    case UI_DECIMAL_CEILING: return !negative;
    default: return false;
    }
}

ui_result round_places(Parts parts, int64_t exponent, ui_decimal_rounding mode, ui_decimal* out) noexcept
{
    const int64_t shift = exponent - parts.exponent;
    if (shift <= 0 || !parts.coefficient) return pack(parts, out);
    // Beyond the last significant digit the value is strictly below half.
    const UInt scale = power10(static_cast<unsigned>((std::min)(shift, int64_t{precision + 1})));
    UInt result = parts.coefficient / scale;
    if (increment(result, parts.coefficient % scale, scale, parts.negative, mode)) ++result;
    if (result && exponent > max_exp + precision - 1) return UI_ERROR_DECIMAL_OVERFLOW;
    return pack({result, result ? static_cast<int>(exponent) : 0, parts.negative}, out);
}

// Rescale operands to avoid premature exponent overflow in intermediate
// products/sums. Only the final pack checks the decimal128 exponent range.
Parts components(Decimal value) noexcept
{
    const auto encoded = bits(value);
    Parts result{};
    unpack(&encoded, result);
    return result;
}

ui_result sum(Parts a, Parts b, bool& inexact, ui_decimal* out) noexcept
{
    if (!a.coefficient) return pack(b, out);
    if (!b.coefficient) return pack(a, out);
    // Pad both operands to full precision before aligning widely different
    // cohorts, so the exponent gap reflects the gap in significant digits.
    const int common = (std::min)(a.exponent, b.exponent);
    auto expand = [](Parts value) {
        while (value.coefficient < limit / 10u) {
            value.coefficient *= 10u;
            --value.exponent;
        }
        return value;
    };
    auto x = expand(a), y = expand(b);
    if (x.exponent < y.exponent) std::swap(x, y);
    const int gap = x.exponent - y.exponent;
    if (gap > precision + 1) {
        inexact = true;
        return pack(x, out);
    }
    const Decimal left{x.coefficient, gap}, right{y.coefficient, 0};
    Parts result = components((x.negative ? -left : left) + (y.negative ? -right : right));
    result.exponent += y.exponent;
    // With different normalized exponents the last digit of the smaller
    // quantum survives exactly iff the sum retains that quantum.
    if (result.coefficient && result.exponent > common) {
        inexact = a.exponent != b.exponent ||
            (a.negative == b.negative && (a.coefficient + b.coefficient) % 10u != 0u);
    }
    return pack(result, out);
}

// Keep the integer remainder through the last digit. A rounded quotient
// multiplied back by its divisor is not a reliable exactness test.
ui_result quotient(Parts a, Parts b, bool& inexact, ui_decimal* out) noexcept
{
    if (!b.coefficient) return UI_ERROR_DIVIDE_BY_ZERO;
    if (!a.coefficient) { *out = {}; return UI_OK; }
    int exponent = a.exponent - b.exponent;
    const bool negative = a.negative != b.negative;
    UInt q = a.coefficient / b.coefficient, r = a.coefficient % b.coefficient;
    if (exponent < min_exp) {
        // Discard at least one integer digit. Fold the fractional remainder
        // into a sticky digit to distinguish exact ties from values above.
        if (min_exp - exponent > precision) return UI_ERROR_DECIMAL_UNDERFLOW;
        const UInt scale = power10(min_exp - exponent);
        const UInt discarded = (q % scale) * 10u + unsigned(bool(r));
        q /= scale;
        r = discarded;
        b.coefficient = scale * 10u;
        exponent = min_exp;
    } else {
        while (r && q < limit / 10u && exponent > min_exp) {
            r *= 10u;
            q = q * 10u + r / b.coefficient;
            r %= b.coefficient;
            --exponent;
        }
    }
    if (increment(q, r, b.coefficient, negative, UI_DECIMAL_HALF_EVEN)) ++q;
    if (!q) return UI_ERROR_DECIMAL_UNDERFLOW;
    inexact = bool(r);
    return pack({q, exponent, negative}, out);
}

// Subnormal products must be rounded once, directly to the minimum
// exponent. Split the 68-digit exact product into two base-10^34 limbs.
// Rounding to 34 digits first could create a spurious halfway case.
ui_result tiny_product(UInt a, UInt b, int drop, bool negative, bool& inexact, ui_decimal* out) noexcept
{
    if (drop > 2 * precision) return UI_ERROR_DECIMAL_UNDERFLOW;
    constexpr UInt half = power10(precision / 2);
    const UInt cross = (a / half) * (b % half) + (a % half) * (b / half);
    UInt low = (a % half) * (b % half) + (cross % half) * half;
    const UInt high = (a / half) * (b / half) + cross / half + low / limit;
    low %= limit;
    UInt scale, q, r;
    if (drop <= precision) {
        scale = power10(drop);
        q = high * (limit / scale) + low / scale;
        r = low % scale;
    } else {
        scale = power10(drop - precision);
        q = high / scale;
        r = (high % scale) * 10u + unsigned(bool(low));
        scale *= 10u;
    }
    if (increment(q, r, scale, negative, UI_DECIMAL_HALF_EVEN)) ++q;
    if (!q) return UI_ERROR_DECIMAL_UNDERFLOW;
    inexact = bool(r);
    return pack({q, min_exp, negative}, out);
}

ui_result product(Parts a, Parts b, bool& inexact, ui_decimal* out) noexcept
{
    if (!a.coefficient || !b.coefficient) { *out = {}; return UI_OK; }
    const int exponent = a.exponent + b.exponent;
    const bool negative = a.negative != b.negative;
    Parts result = components(Decimal{a.coefficient, 0} * Decimal{b.coefficient, 0});
    result.exponent += exponent;
    result.negative = negative;
    if (result.exponent < min_exp) {
        return tiny_product(a.coefficient, b.coefficient, min_exp - exponent, negative, inexact, out);
    }
    // Normalized operands have no trailing decimal zeros. A discarded
    // digit can therefore be zero only for a pair of factors 2 and 5.
    int discarded = result.exponent - exponent;
    if (discarded > 0) {
        if (a.coefficient.low & 1) std::swap(a, b);
        while (discarded && !(a.coefficient.low & 1) && b.coefficient % 5u == 0u) {
            a.coefficient /= 2u;
            b.coefficient /= 5u;
            --discarded;
        }
        inexact = discarded != 0;
    }
    return pack(result, out);
}

enum class Operation { add, subtract, multiply, divide };
ui_result calculate(Operation op, const ui_decimal* left, const ui_decimal* right, bool exact, ui_decimal* out) noexcept
{
    Parts a{}, b{};
    if (!out || !unpack(left, a) || !unpack(right, b)) return UI_ERROR_INVALID_ARGUMENT;
    ui_decimal result{};
    bool inexact = false;
    ui_result status;
    switch (op) {
    case Operation::subtract: b.negative = !b.negative; [[fallthrough]];
    case Operation::add: status = sum(a, b, inexact, &result); break;
    case Operation::multiply: status = product(a, b, inexact, &result); break;
    case Operation::divide: status = quotient(a, b, inexact, &result); break;
    default: return UI_ERROR_INVALID_ARGUMENT;
    }
    if (status != UI_OK) return status;
    if (exact && inexact) return UI_ERROR_DECIMAL_INEXACT;
    *out = result;
    return UI_OK;
}
} // namespace

ui_result ui_decimal_parse(const char* text, ui_decimal* out) { return parse(text, out); }

ui_result ui_decimal_format(const ui_decimal* value, char* buffer, size_t capacity, size_t* required)
{
    Parts parts{};
    if (!unpack(value, parts) || (!buffer && (capacity || !required))) return UI_ERROR_INVALID_ARGUMENT;
    char text[UI_DECIMAL_TEXT_CAPACITY];
    const size_t count = format(parts, text);
    if (required) *required = count;
    if (!buffer) return UI_OK;
    if (capacity < count) return UI_ERROR_BUFFER_TOO_SMALL;
    std::memcpy(buffer, text, count);
    return UI_OK;
}

ui_result ui_decimal_from_int(int64_t value, ui_decimal* out)
{
    if (!out) return UI_ERROR_INVALID_ARGUMENT;
    return pack({UInt{value < 0 ? uint64_t{0} - static_cast<uint64_t>(value) : static_cast<uint64_t>(value)}, 0, value < 0}, out);
}
ui_result ui_decimal_from_uint(uint64_t value, ui_decimal* out)
{
    if (!out) return UI_ERROR_INVALID_ARGUMENT;
    return pack({UInt{value}, 0, false}, out);
}
ui_result ui_decimal_to_int(const ui_decimal* value, int64_t* out) { return to_integer(value, out); }
ui_result ui_decimal_to_uint(const ui_decimal* value, uint64_t* out) { return to_integer(value, out); }

ui_result ui_decimal_compare(const ui_decimal* left, const ui_decimal* right, int* order)
{
    Parts a{}, b{};
    if (!order || !unpack(left, a) || !unpack(right, b)) return UI_ERROR_INVALID_ARGUMENT;
    // All BID zero cohorts, including negative zero, compare equally.
    if (!a.coefficient || !b.coefficient) {
        *order = a.coefficient ? (a.negative ? -1 : 1) : b.coefficient ? (b.negative ? 1 : -1) : 0;
        return UI_OK;
    }
    const auto x = from_bid_d128(UInt{left->high, left->low});
    const auto y = from_bid_d128(UInt{right->high, right->low});
    *order = x < y ? -1 : (y < x ? 1 : 0);
    return UI_OK;
}

ui_result ui_decimal_round(const ui_decimal* value, int32_t places, ui_decimal_rounding mode, ui_decimal* out)
{
    Parts parts{};
    if (!out || !unpack(value, parts) || mode < UI_DECIMAL_HALF_EVEN || mode > UI_DECIMAL_CEILING)
        return UI_ERROR_INVALID_ARGUMENT;
    return round_places(parts, -int64_t{places}, mode, out);
}

#define UI_DECIMAL_BINARY(name, op) \
    ui_result ui_decimal_##name(const ui_decimal* a, const ui_decimal* b, ui_decimal* out) \
    { return calculate(Operation::op, a, b, false, out); } \
    ui_result ui_decimal_##name##_exact(const ui_decimal* a, const ui_decimal* b, ui_decimal* out) \
    { return calculate(Operation::op, a, b, true, out); }
UI_DECIMAL_BINARY(add, add)
UI_DECIMAL_BINARY(sub, subtract)
UI_DECIMAL_BINARY(mul, multiply)
UI_DECIMAL_BINARY(div, divide)
#undef UI_DECIMAL_BINARY
