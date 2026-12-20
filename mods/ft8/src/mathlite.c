/* Small versions of the C math functions the FT8 module and ft8_lib use, MIT.
 * newlib's libm versions are exact to the last bit but large (the double sin
 * and cos alone pull in about 4.5 KB of argument reduction); these are good
 * to about 1e-7, which is far below what FT8 needs.
 * Defined in the module, they take the place of libm's for the module only
 * (the harness keeps a module's other symbols local).
 * Methods (general numerical analysis, not from any FT8 or IC-705 source):
 *   sin/cos: reduce by multiples of pi/2, Taylor series to x^9 / x^10 on
 *            [-pi/4, pi/4] (error < 1e-9 before rounding)
 *   exp:     x = k ln2 + r, |r| <= ln2/2, Taylor series to r^7, times 2^k
 *   log:     x = m 2^e, m in [sqrt(1/2), sqrt(2)), s = (m-1)/(m+1),
 *            log m = 2 (s + s^3/3 + ... + s^9/9)
 *   erf:     Abramowitz and Stegun 7.1.26 (error < 1.5e-7)
 *   sqrt:    the VFP's own square root instruction */
#include <stdint.h>

static float from_bits(uint32_t u)
{
    union { uint32_t u; float f; } v = { u };
    return v.f;
}

static uint32_t to_bits(float f)
{
    union { float f; uint32_t u; } v = { f };
    return v.u;
}

static int nearest(float x)
{
    return (int)(x < 0 ? x - 0.5f : x + 0.5f);
}

/* sin (q = 0) or cos (q = 1) of x */
static float sincos_q(float x, int q)
{
    if (!(x > -1e6f && x < 1e6f))              /* out of range or NaN */
        return 0;
    int k = nearest(x * 0.63661977f);          /* x / (pi/2) */
    float r = x - (float)k * 1.5703125f;       /* pi/2 in two parts */
    r -= (float)k * 4.8382679e-4f;
    float r2 = r * r;
    float s = r * (1 + r2 * (-1.0f / 6 + r2 * (1.0f / 120 + r2 * (-1.0f / 5040 + r2 * (1.0f / 362880)))));
    float c = 1 + r2 * (-0.5f + r2 * (1.0f / 24 + r2 * (-1.0f / 720 + r2 * (1.0f / 40320 + r2 * (-1.0f / 3628800)))));
    switch ((unsigned)(k + q) & 3u) {
    case 0: return s;
    case 1: return c;
    case 2: return -s;
    default: return -c;
    }
}

float sinf(float x) { return sincos_q(x, 0); }
float cosf(float x) { return sincos_q(x, 1); }
double sin(double x) { return sincos_q((float)x, 0); }      /* kiss_fft's twiddles (stored as float) */
double cos(double x) { return sincos_q((float)x, 1); }

float expf(float x)
{
    if (x != x)
        return x;
    if (x > 88.3f)
        return from_bits(0x7F800000u);
    if (x < -87.3f)
        return 0;
    int k = nearest(x * 1.4426950f);
    float r = x - (float)k * 0.69314575f;      /* ln 2 in two parts */
    r -= (float)k * 1.4286068e-6f;
    float p = 1 + r * (1 + r * (0.5f + r * (1.0f / 6 + r * (1.0f / 24 + r * (1.0f / 120 + r * (1.0f / 720 + r * (1.0f / 5040)))))));
    return p * from_bits((uint32_t)(k + 127) << 23);
}

float logf(float x)
{
    uint32_t u = to_bits(x);
    if (x != x || (u >> 31))
        return from_bits(0x7FC00000u);         /* NaN for x < 0 */
    if (x == 0)
        return from_bits(0xFF800000u);         /* -inf */
    if (u >= 0x7F800000u)
        return x;
    int e = 0;
    if (u < 0x00800000u) {                     /* subnormal: scale up by 2^23 */
        u = to_bits(x * 8388608.0f);
        e = -23;
    }
    e += (int)(u >> 23) - 127;
    float m = from_bits((u & 0x007FFFFFu) | 0x3F800000u);   /* [1, 2) */
    if (m > 1.4142136f) {
        m *= 0.5f;
        e++;
    }
    float s = (m - 1) / (m + 1), s2 = s * s;
    float l = 2 * s * (1 + s2 * (1.0f / 3 + s2 * (1.0f / 5 + s2 * (1.0f / 7 + s2 * (1.0f / 9)))));
    return l + (float)e * 0.69314718f;
}

float log10f(float x) { return logf(x) * 0.43429448f; }

float powf(float x, float y)
{
    if (y == 0)
        return 1;
    if (x == 0)
        return y > 0 ? 0 : from_bits(0x7F800000u);
    return expf(y * logf(x));                  /* x < 0 gives NaN (not used here) */
}

float erff(float x)
{
    float a = x < 0 ? -x : x;
    float t = 1 / (1 + 0.3275911f * a);
    float p = t * (0.254829592f + t * (-0.284496736f + t * (1.421413741f + t * (-1.453152027f + t * 1.061405429f))));
    float y = 1 - p * expf(-a * a);
    return x < 0 ? -y : y;
}

float fabsf(float x) { return from_bits(to_bits(x) & 0x7FFFFFFFu); }

float sqrtf(float x)
{
    float r;
    __asm__("vsqrt.f32 %0, %1" : "=t"(r) : "t"(x));
    return r;
}

double sqrt(double x)
{
    double r;
    __asm__("vsqrt.f64 %P0, %P1" : "=w"(r) : "w"(x));
    return r;
}

double floor(double x)                         /* kiss_fft: floor(sqrt(n)), small */
{
    if (!(x > -2147483648.0 && x < 2147483647.0))
        return x;
    int i = (int)x;
    if ((double)i > x)
        i--;
    return (double)i;
}

/* libc's atoi pulls in strtol and the ctype table (ft8_lib's CQ nnn) */
int atoi(const char *s)
{
    int sign = 1, v = 0;
    while (*s == ' ' || (*s >= '\t' && *s <= '\r'))
        s++;
    if (*s == '-' || *s == '+')
        sign = *s++ == '-' ? -1 : 1;
    while (*s >= '0' && *s <= '9')
        v = v * 10 + (*s++ - '0');
    return sign * v;
}
