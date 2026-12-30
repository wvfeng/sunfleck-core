"""Check the public decimal C ABI against an independent decimal128 context."""
import argparse
import ctypes as c
import decimal as d
from pathlib import Path
import random


class Bid(c.Structure):
    _fields_ = [("high", c.c_uint64), ("low", c.c_uint64)]


def pairs():
    rng = random.Random(429)

    def number():
        size = rng.choice([1, 2, 10, 16, 17, 18, 28, 31, 32, 33, 34, 34, 34])
        digits = rng.choice([rng.randrange(1, 10**size), 10**size - 1, rng.randrange(1, 10**size), 5, 1])
        exponent = rng.choice([rng.randint(-6176, 6111), rng.randint(-70, 70), -6176, 6111, 0, 0, 0, 0])
        sign = "-" if rng.randrange(2) else ""
        return d.Decimal(f"{sign}{digits}e{exponent}")

    for i in range(6000):
        a, b = number(), number()
        if i % 20 == 0:
            a = d.Decimal(0)
        if i % 19 == 0:
            b = d.Decimal(0)
        if i % 17 == 0:
            b = a
        if i % 23 == 0:
            b = a.copy_negate()
        yield a, b

    # Around powers of ten, the next smaller number can be ten times
    # closer than the next larger one. Exercise both sides of halfway.
    for i in range(11500):
        if i % 2 == 0:
            a = rng.choice(["1", "1000", "1." + "0" * 32 + "1", "1." + "9" * 33, "0." + "9" * 34])
            digits = rng.choice([1, 3, 4, 5, 6, 7, 9, 10, 11, 15, 49, 50, 51, 55, 89, 99, 100, 150, 550, 555, 999])
            yield d.Decimal(a), d.Decimal(f"{digits}e-{rng.randrange(30, 39)}")
        else:
            yield d.Decimal(rng.randrange(1, 10**34)), d.Decimal(f"{rng.randrange(1, 10**34)}e{rng.randrange(-38, 5)}")


def check(library):
    lib = c.CDLL(str(library.resolve()))
    pointer = c.POINTER(Bid)
    lib.ui_decimal_parse.argtypes = [c.c_char_p, pointer]
    lib.ui_decimal_format.argtypes = [pointer, c.c_char_p, c.c_size_t, c.POINTER(c.c_size_t)]
    lib.ui_decimal_compare.argtypes = [pointer, pointer, c.POINTER(c.c_int)]
    ctx = d.Context(prec=34, Emin=-6143, Emax=6144, clamp=1, rounding=d.ROUND_HALF_EVEN, traps=[])
    ops = {"add": ctx.add, "sub": ctx.subtract, "mul": ctx.multiply, "div": ctx.divide}
    for name in ops:
        for suffix in ("", "_exact"):
            getattr(lib, "ui_decimal_" + name + suffix).argtypes = [pointer, pointer, pointer]

    def decode(value):
        buffer = c.create_string_buffer(48)
        if lib.ui_decimal_format(value, buffer, len(buffer), None):
            raise AssertionError(("invalid result", value.high, value.low))
        return d.Decimal(buffer.value.decode("ascii"))

    def encode(number):
        value = Bid()
        if lib.ui_decimal_parse(str(number).encode("ascii"), value) or decode(value) != number:
            raise AssertionError(("round trip", number))
        return value

    count = 0
    for a, b in pairs():
        x, y = encode(a), encode(b)
        order = c.c_int()
        if lib.ui_decimal_compare(x, y, order) or order.value != int(a > b) - int(a < b):
            raise AssertionError(("compare", a, b, order.value))
        for name, op in ops.items():
            ctx.clear_flags()
            result = op(a, b)
            for suffix in ("", "_exact"):
                expected = 0
                if name == "div" and not b:
                    expected = 14  # UI_ERROR_DIVIDE_BY_ZERO, including 0/0
                elif result.is_infinite():
                    expected = 11  # UI_ERROR_DECIMAL_OVERFLOW
                elif not result and ctx.flags[d.Inexact]:
                    expected = 12  # UI_ERROR_DECIMAL_UNDERFLOW
                elif suffix and ctx.flags[d.Inexact]:
                    expected = 13  # UI_ERROR_DECIMAL_INEXACT
                out = Bid(424242, 55555)
                status = getattr(lib, "ui_decimal_" + name + suffix)(x, y, out)
                if status != expected:
                    raise AssertionError((name + suffix, a, b, "status", status, expected))
                if status:
                    if (out.high, out.low) != (424242, 55555):
                        raise AssertionError((name + suffix, a, b, "failure changed destination"))
                elif decode(out) != result:
                    raise AssertionError((name + suffix, a, b, decode(out), result))
                count += 1
    print(f"{library.name}: {count} arithmetic results matched decimal128, seed 429")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("library", type=Path, nargs="+")
    for path in parser.parse_args().library:
        check(path)
