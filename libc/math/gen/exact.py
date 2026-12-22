"""Exact-enough elementary functions on top of decimal (standard library only).

Shared by gen_tables.py (constants and polynomial coefficients) and by
test/adjudicate.py (the true-error judge). Nothing here calls a libm.
"""
from decimal import Decimal as D, getcontext, localcontext, ROUND_HALF_EVEN

getcontext().prec = 60
getcontext().Emin = -999999
getcontext().Emax = 999999

_pi_cache = {}


def _atan_inv(n, one):
    """atan(1/n) * one, integers (Gregory series)."""
    total = term = one // n
    k, sign, n2 = 1, 1, n * n
    while term:
        term //= n2
        k += 2
        sign = -sign
        total += sign * (term // k)
    return total


def pi_int(bits):
    """floor(pi * 2^bits), by Machin's formula."""
    if bits not in _pi_cache:
        one = 1 << (bits + 32)
        v = 16 * _atan_inv(5, one) - 4 * _atan_inv(239, one)
        _pi_cache[bits] = v >> 32
    return _pi_cache[bits]


def pi():
    bits = int(getcontext().prec * 3.33) + 16
    return D(pi_int(bits)) / D(1 << bits)


def exp(x):
    return x.exp()


def ln(x):
    return x.ln()


def expm1(x):
    if abs(x) > D("0.5"):
        return x.exp() - 1
    term, total, k = x, x, 1
    eps = D(10) ** -(getcontext().prec + 2)
    while term and abs(term) > abs(total) * eps:
        k += 1
        term = term * x / k
        total += term
    return total


def log1p(x):
    if abs(x) > D("0.01"):
        return (1 + x).ln()
    total, term, k = D(0), x, 1
    eps = D(10) ** -(getcontext().prec + 2)
    while term and abs(term) > abs(x) * eps:
        total += term / k if k % 2 else -term / k
        term *= x
        k += 1
    return total


def _sincos_small(r):
    eps = D(10) ** -(getcontext().prec + 2)
    r2 = r * r
    s = t = r
    k = 1
    while t and abs(t) > abs(r) * eps:
        t = -t * r2 / ((k + 1) * (k + 2))
        s += t
        k += 2
    c = t = D(1)
    k = 0
    while t and abs(t) > eps:
        t = -t * r2 / ((k + 1) * (k + 2))
        c += t
        k += 2
    return s, c


def sincos(x):
    """sin x, cos x for any finite x (reduction with as many digits as needed)."""
    with localcontext() as ctx:
        extra = max(x.adjusted(), 0) if x else 0
        ctx.prec = getcontext().prec + extra + 30
        half = pi() / 2
        n = (x / half).to_integral_value(rounding=ROUND_HALF_EVEN)
        r = x - n * half
        q = int(n) % 4
    s, c = _sincos_small(+r)
    return [(s, c), (c, -s), (-s, -c), (-c, s)][q]


def sin(x):
    return sincos(x)[0]


def cos(x):
    return sincos(x)[1]


def tan(x):
    s, c = sincos(x)
    return s / c


def atan(x):
    if abs(x) > 1:
        r = pi() / 2 - atan(1 / abs(x))
        return r if x > 0 else -r
    halvings = 0
    while abs(x) > D("0.1"):
        x = x / (1 + (1 + x * x).sqrt())
        halvings += 1
    eps = D(10) ** -(getcontext().prec + 2)
    x2 = x * x
    total, term, k = D(0), x, 1
    while term and abs(term) > abs(x) * eps:
        total += term / k
        term = -term * x2
        k += 2
    return total * (1 << halvings)


def atan2(y, x):
    if not x:
        return pi() / 2 if y > 0 else -pi() / 2
    if not y:
        return D(0) if x > 0 else pi().copy_sign(y)
    if x > 0:
        return atan(y / x)
    r = atan(y / x)
    return r + pi() if y > 0 else r - pi()


def asin(x):
    if abs(x) == 1:
        return pi() / 2 * x
    return atan(x / ((1 - x) * (1 + x)).sqrt())


def acos(x):
    if x == 1:
        return D(0)
    if x == -1:
        return pi()
    return atan2(((1 - x) * (1 + x)).sqrt(), x) if x else pi() / 2


def sinh(x):
    if abs(x) > 1:
        e = x.exp()
        return (e - 1 / e) / 2
    e = expm1(x)
    return (e + e / (e + 1)) / 2


def cosh(x):
    e = x.exp()
    return (e + 1 / e) / 2


def tanh(x):
    if abs(x) > 100:
        return D(1) if x > 0 else D(-1)
    e = expm1(2 * x)
    return e / (e + 2)


def asinh(x):
    r = log1p(abs(x) + x * x / (1 + (1 + x * x).sqrt()))
    return r if x >= 0 else -r


def acosh(x):
    t = x - 1
    return log1p(t + (t * (x + 1)).sqrt())


def atanh(x):
    return log1p(2 * x / (1 - x)) / 2


def cbrt(x):
    if not x:
        return x
    a = abs(x)
    y = (a.ln() / 3).exp()
    y = (2 * y + a / (y * y)) / 3
    return y if x > 0 else -y


def log2(x):
    return x.ln() / D(2).ln()


def log10(x):
    return x.ln() / D(10).ln()


def exp2(x):
    return (x * D(2).ln()).exp()


def power(x, y):
    if x < 0:
        r = (y * (-x).ln()).exp()
        return -r if int(y) % 2 else r
    return (y * x.ln()).exp()


def hypot(x, y):
    return (x * x + y * y).sqrt()
