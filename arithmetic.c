/* The distribution's libgcc targets a newer 68k. Keep these helpers 68000-safe. */
typedef unsigned long u32;
typedef long s32;

u32 __udivsi3(u32 numerator, u32 denominator)
{
    u32 quotient = 0, remainder = 0;
    int bit;
    if (!denominator) return 0;
    for (bit = 31; bit >= 0; --bit) {
        u32 carry = remainder >> 31;
        remainder = (remainder << 1) | ((numerator >> bit) & 1);
        if (carry || remainder >= denominator) {
            remainder -= denominator;
            quotient |= 1UL << bit;
        }
    }
    return quotient;
}

s32 __divsi3(s32 numerator, s32 denominator)
{
    int negative = (numerator < 0) != (denominator < 0);
    u32 a = numerator < 0 ? 0UL - (u32)numerator : (u32)numerator;
    u32 b = denominator < 0 ? 0UL - (u32)denominator : (u32)denominator;
    u32 result = __udivsi3(a, b);
    return (s32)(negative ? 0UL - result : result);
}

/* GCC also emits this for wide wall-setup interpolation remainders. */
s32 __modsi3(s32 numerator, s32 denominator)
{
    u32 a = numerator < 0 ? 0UL - (u32)numerator : (u32)numerator;
    u32 b = denominator < 0 ? 0UL - (u32)denominator : (u32)denominator;
    u32 remainder = 0;
    int bit;
    if (!b) return 0;
    for (bit = 31; bit >= 0; --bit) {
        u32 carry = remainder >> 31;
        remainder = (remainder << 1) | ((a >> bit) & 1);
        if (carry || remainder >= b) remainder -= b;
    }
    return (s32)(numerator < 0 ? 0UL - remainder : remainder);
}
