/*
** Math helper functions for assembler VM.
** Copyright (C) 2005-2026 Mike Pall. See Copyright Notice in luajit.h
*/

#define lj_vmmath_c
#define LUA_CORE

#include <errno.h>
#include <math.h>

#include "lj_obj.h"
#include "lj_ir.h"
#include "lj_vm.h"

#if LJ_TARGET_X86
int64_t (*lj_vm_num2i64_ptr)(double x) = lj_vm_num2i64;
uint64_t (*lj_vm_num2u64_ptr)(double x) = lj_vm_num2u64;
#endif

/* -- Wrapper functions --------------------------------------------------- */

#if LJ_TARGET_X86 && __ELF__ && __PIC__
/* Wrapper functions to deal with the ELF/x86 PIC disaster. */
LJ_FUNCA double lj_wrap_log(double x) { return log(x); }
LJ_FUNCA double lj_wrap_log10(double x) { return log10(x); }
LJ_FUNCA double lj_wrap_exp(double x) { return exp(x); }
LJ_FUNCA double lj_wrap_sin(double x) { return sin(x); }
LJ_FUNCA double lj_wrap_cos(double x) { return cos(x); }
LJ_FUNCA double lj_wrap_tan(double x) { return tan(x); }
LJ_FUNCA double lj_wrap_asin(double x) { return asin(x); }
LJ_FUNCA double lj_wrap_acos(double x) { return acos(x); }
LJ_FUNCA double lj_wrap_atan(double x) { return atan(x); }
LJ_FUNCA double lj_wrap_sinh(double x) { return sinh(x); }
LJ_FUNCA double lj_wrap_cosh(double x) { return cosh(x); }
LJ_FUNCA double lj_wrap_tanh(double x) { return tanh(x); }
LJ_FUNCA double lj_wrap_atan2(double x, double y) { return atan2(x, y); }
LJ_FUNCA double lj_wrap_pow(double x, double y) { return pow(x, y); }
LJ_FUNCA double lj_wrap_fmod(double x, double y) { return fmod(x, y); }
#endif

/* -- XRAY: Go's math.Pow and Lua's % as gopher-lua computes them -------- */

/* Go's Exp takes its FMA path on CPUs with AVX and FMA (set by Xray). */
static int go_fma;

LUA_API void luaJIT_xray_set_fma(int on)
{
  go_fma = on;
}

static double go_bits(uint64_t u) { TValue t; t.u64 = u; return t.n; }
static uint64_t go_u64(double n) { TValue t; t.n = n; return t.u64; }

/* Go archExp (exp_amd64.s), its FMA path a separate body (GO_EXP_FMA). */
#define GO_EXP_BODY(FMA) \
  static const double c[9] = { \
    0.5, 1.0, 2.0, 1.6666666666666666667e-1, 4.1666666666666666667e-2, \
    8.3333333333333333333e-3, 1.3888888888888888889e-3, \
    1.9841269841269841270e-4, 2.4801587301587301587e-5 \
  }; \
  const double ln2u = 0.69314718055966295651160180568695068359375; \
  const double ln2l = 0.28235290563031577122588448175013436025525412068e-12; \
  uint64_t bits = go_u64(x); \
  double scaled, kf, x0, p, t; \
  int32_t k; \
  int i; \
  if ((bits & ~U64x(80000000,00000000)) >= U64x(7ff00000,00000000)) \
    return bits == U64x(fff00000,00000000) ? 0.0 : x; \
  if (x > 7.09782712893384e+02) return go_bits(U64x(7ff00000,00000000)); \
  scaled = x * 1.4426950408889634073599246810018920; \
  /* CVTSD2SL: to nearest, ties to even (by adding and taking 1.5*2^52). */ \
  if (fabs(scaled) < 2147483648.0) \
    k = (int32_t)((scaled + 6755399441055744.0) - 6755399441055744.0); \
  else \
    k = (int32_t)0x80000000u; \
  kf = (double)k; \
  if (FMA) { \
    x0 = GO_FMA(-ln2u, kf, x); \
    x0 = GO_FMA(-ln2l, kf, x0); \
    x0 *= 0.0625; \
    p = c[8]; \
    p = GO_FMA(p, x0, c[7]); p = GO_FMA(p, x0, c[6]); \
    p = GO_FMA(p, x0, c[5]); p = GO_FMA(p, x0, c[4]); \
    p = GO_FMA(p, x0, c[3]); p = GO_FMA(p, x0, c[0]); \
    p = GO_FMA(p, x0, c[1]); \
    x0 *= p; \
    for (i = 0; i < 3; i++) { t = x0 + c[2]; x0 *= t; } \
    t = x0 + c[2]; \
    x0 = GO_FMA(x0, t, c[1]); \
  } else { \
    x0 = x - kf * ln2u; \
    x0 -= kf * ln2l; \
    x0 *= 0.0625; \
    p = c[8] * x0; \
    p = (p + c[7]) * x0; p = (p + c[6]) * x0; p = (p + c[5]) * x0; \
    p = (p + c[4]) * x0; p = (p + c[3]) * x0; p = (p + c[0]) * x0; \
    p += c[1]; \
    x0 *= p; \
    for (i = 0; i < 4; i++) x0 *= x0 + c[2]; \
    x0 += c[1]; \
  } \
  k = (int32_t)((uint32_t)k + 0x3ff); \
  if (k <= 0) { \
    if (k < -52) return 0.0; \
    x0 *= go_bits((uint64_t)(k + 0x3fe) << 52); \
    return x0 * go_bits(U64x(00100000,00000000)); \
  } \
  if (k >= 0x7ff) return go_bits(U64x(7ff00000,00000000)); \
  return x0 * go_bits((uint64_t)k << 52);

#if defined(__GNUC__) && LJ_TARGET_X64
/* The FMA instructions inline (the CPU has them when go_fma is set). */
#define GO_FMA(a, b, c)	__builtin_fma((a), (b), (c))
__attribute__((target("fma"))) static double go_exp_fma(double x)
{
  GO_EXP_BODY(1)
}
#undef GO_FMA
#else
#define go_exp_fma(x)	go_exp_soft(x, 1)
#endif

#define GO_FMA(a, b, c)	fma((a), (b), (c))
static double go_exp_soft(double x, int fused)
{
  GO_EXP_BODY(fused)
}
#undef GO_FMA

static double go_exp(double x)
{
  return go_fma ? go_exp_fma(x) : go_exp_soft(x, 0);
}

/* Go archLog (log_amd64.s). */
static double go_log(double x)
{
  uint64_t bits = go_u64(x);
  double f1, k, f, s, s2, s4, t1, t2, r, hfsq;
  if ((bits & ~U64x(80000000,00000000)) == 0) return go_bits(U64x(fff00000,00000000));
  if ((int64_t)bits < 0) return go_bits(U64x(7ff80000,00000001));
  if (bits >= U64x(7ff00000,00000000)) return x;
  f1 = go_bits((bits & U64x(000fffff,ffffffff)) | U64x(3fe00000,00000000));
  k = (double)((int32_t)((bits >> 52) & 0x7ff) - 0x3fe);
  if (f1 <= 7.07106781186547524401e-01) { k -= 1.0; f1 *= 2.0; }
  f = f1 - 1.0;
  s = f / (2.0 + f);
  s2 = s * s;
  s4 = s2 * s2;
  t1 = s2 * (((1.479819860511658591e-01 * s4 + 1.818357216161805012e-01) * s4 +
	      2.857142874366239149e-01) * s4 + 6.666666666666735130e-01);
  t2 = s4 * ((1.531383769920937332e-01 * s4 + 2.222219843214978396e-01) * s4 +
	     3.999999999940941908e-01);
  r = t1 + t2;
  hfsq = 0.5 * f * f;
  return k * 6.93147180369123816490e-01 -
	 ((hfsq - (s * (hfsq + r) + k * 1.90821492927058770002e-10)) - f);
}

static double go_normalize(double x, int64_t *e)
{
  if (fabs(x) < 2.2250738585072014e-308) { *e = -52; return x * 4503599627370496.0; }
  *e = 0;
  return x;
}

/* Go Frexp. */
static double go_frexp(double f, int64_t *exp)
{
  uint64_t x;
  int64_t e;
  *exp = 0;
  if (f == 0 || f != f || f - f != 0) return f;
  f = go_normalize(f, &e);
  x = go_u64(f);
  *exp = e + (int64_t)((x >> 52) & 0x7ff) - 1023 + 1;
  x &= ~(U64x(000007ff,00000000) << 20);
  x |= (uint64_t)1022 << 52;
  return go_bits(x);
}

/* Go Ldexp. */
static double go_ldexp(double frac, int64_t exp)
{
  uint64_t x;
  int64_t e;
  double m = 1.0;
  if (frac == 0 || frac != frac || frac - frac != 0) return frac;
  frac = go_normalize(frac, &e);
  exp += e;
  x = go_u64(frac);
  exp += (int64_t)((x >> 52) & 0x7ff) - 1023;
  if (exp < -1075) return copysign(0.0, frac);
  if (exp > 1023) return frac < 0 ? -go_bits(U64x(7ff00000,00000000)) :
				    go_bits(U64x(7ff00000,00000000));
  if (exp < -1022) { exp += 53; m = 1.0 / 9007199254740992.0; }
  x &= ~(U64x(000007ff,00000000) << 20);
  x |= (uint64_t)(exp + 1023) << 52;
  return m * go_bits(x);
}

/* trunc() without the libm call. */
static LJ_AINLINE double go_trunc(double x)
{
  return fabs(x) < 4503599627370496.0 ? copysign((double)(int64_t)x, x) : x;
}

static int go_is_odd_int(double x)
{
  double xi;
  if (fabs(x) >= 9007199254740992.0) return 0;
  xi = go_trunc(x);
  return copysign(x - xi, x) == 0 && ((int64_t)xi & 1) == 1;
}

/* Go math.Pow (gopher-lua's ^). */
double lj_vm_gopow(double x, double y)
{
  double yi, yf, a1 = 1.0, x1, inf = go_bits(U64x(7ff00000,00000000));
  int64_t ae = 0, xe, i;
  if (y == 0 || x == 1) return 1;
  if (y == 1) return x;
  if (x != x || y != y) return go_bits(U64x(7ff80000,00000001));
  if (x == 0) {
    if (y < 0) return (signbit(x) && go_is_odd_int(y)) ? -inf : inf;
    if (y > 0) return (signbit(x) && go_is_odd_int(y)) ? x : 0;
  }
  if (y - y != 0) {  /* y is infinite. */
    if (x == -1) return 1;
    if ((fabs(x) < 1) == (y > 0)) return 0;
    return inf;
  }
  if (x - x != 0) {  /* x is infinite. */
    if (x < 0) return lj_vm_gopow(1 / x, -y);
    if (y < 0) return 0;
    if (y > 0) return inf;
  }
  if (y == 0.5) return sqrt(x);
  if (y == -0.5) return 1 / sqrt(x);
  if (fabs(y) < 2147483648.0 && y == (double)(int32_t)y) {
    /* An integer y: Go multiplies x's mantissa by its squares in this
    ** order and scales by 2^n once; while every product is normal and
    ** finite, multiplying x itself rounds the same.
    */
    uint32_t n = y < 0 ? (uint32_t)-(int32_t)y : (uint32_t)y;
    double a = 1, p = x;
    for (;;) {
      if (n & 1) a *= p;
      n >>= 1;
      if (!n) break;
      p *= p;
    }
    if (fabs(a) >= 2.2250738585072014e-308 && a - a == 0) {
      if (y > 0) return a;
      p = 1 / a;
      if (fabs(p) >= 2.2250738585072014e-308 && p - p == 0) return p;
    }
  }
  yi = go_trunc(fabs(y));
  yf = copysign(fabs(y) - yi, fabs(y));
  if (yf != 0 && x < 0) return go_bits(U64x(7ff80000,00000001));
  if (yi >= 9223372036854775808.0) {
    if (x == -1) return 1;
    if ((fabs(x) < 1) == (y > 0)) return 0;
    return inf;
  }
  if (yf != 0) {
    if (yf > 0.5) { yf--; yi++; }
    a1 = go_exp(yf * go_log(x));
  }
  x1 = go_frexp(x, &xe);
  for (i = (int64_t)yi; i != 0; i >>= 1) {
    if (xe < -(1 << 12) || (1 << 12) < xe) { ae += xe; break; }
    if ((i & 1) == 1) { a1 *= x1; ae += xe; }
    x1 *= x1;
    xe <<= 1;
    if (x1 < .5) { x1 += x1; xe--; }
  }
  if (y < 0) { a1 = 1 / a1; ae = -ae; }
  return go_ldexp(a1, ae);
}

/* Go's math.Log and math.Exp, and the rest of Go's math as Xray sets it
** (luaJIT_xray_set_gomath: log10 sin cos tan asin acos atan sinh cosh tanh,
** then atan2); Go's Sqrt and Mod are IEEE's.
*/
static double (*go_math1[10])(double);
static double (*go_atan2)(double, double);

LUA_API void luaJIT_xray_set_gomath(double (*const f[10])(double),
				    double (*atan2f)(double, double))
{
  int i;
  for (i = 0; i < 10; i++) go_math1[i] = f[i];
  go_atan2 = atan2f;
}

double lj_vm_golog(double x) { return go_log(x); }
double lj_vm_goexp(double x) { return go_exp(x); }
#define GO_MATH1(name, i, c) \
  double lj_vm_go##name(double x) { return go_math1[i] ? go_math1[i](x) : c(x); }
GO_MATH1(log10, 0, log10)
GO_MATH1(sin, 1, sin)
GO_MATH1(cos, 2, cos)
GO_MATH1(tan, 3, tan)
GO_MATH1(asin, 4, asin)
GO_MATH1(acos, 5, acos)
GO_MATH1(atan, 6, atan)
GO_MATH1(sinh, 7, sinh)
GO_MATH1(cosh, 8, cosh)
GO_MATH1(tanh, 9, tanh)
#undef GO_MATH1
double lj_vm_gosqrt(double x) { return sqrt(x); }
double lj_vm_goatan2(double y, double x)
{
  return go_atan2 ? go_atan2(y, x) : atan2(y, x);
}
double lj_vm_gofmod(double x, double y) { return fmod(x, y); }
/* Go's Frexp: 0, an infinity or NaN has exponent 0 (C leaves it open). */
double lj_vm_gofrexp(double x, int *e)
{
  int64_t e64;
  double f = go_frexp(x, &e64);
  *e = (int)e64;
  return f;
}

/* gopher-lua luaModulo (Lua's %): the remainder takes the divisor's sign. */
double lj_vm_gomod(double x, double y)
{
  double v;
  if (fabs(x) < 9007199254740992.0 && fabs(y) < 9007199254740992.0 &&
      y != 0 && x == (double)(int64_t)x && y == (double)(int64_t)y) {
    /* Integers: C's % is the same exact remainder, with x's sign. */
    int64_t r = (int64_t)x % (int64_t)y;
    v = r ? (double)r : copysign(0.0, x);
  } else {
    v = fmod(x, y);  /* Go's math.Mod is the exact remainder too. */
  }
  if ((y > 0 && v < 0) || (y < 0 && v > 0)) v += y;
  return v;
}

/* -- Helper functions ---------------------------------------------------- */

/* Required to prevent the C compiler from applying FMA optimizations.
**
** Yes, there's -ffp-contract and the FP_CONTRACT pragma ... in theory.
** But the current state of C compilers is a mess in this regard.
** Also, this function is not performance sensitive at all.
*/
LJ_NOINLINE static double lj_vm_floormul(double x, double y)
{
  return lj_vm_floor(x / y) * y;
}

double lj_vm_foldarith(double x, double y, int op)
{
  switch (op) {
  case IR_ADD - IR_ADD: return x+y; break;
  case IR_SUB - IR_ADD: return x-y; break;
  case IR_MUL - IR_ADD: return x*y; break;
  case IR_DIV - IR_ADD: return x/y; break;
  case IR_MOD - IR_ADD: return lj_vm_gomod(x, y); break;  /* XRAY */
  case IR_POW - IR_ADD: return lj_vm_gopow(x, y); break;  /* XRAY */
  case IR_NEG - IR_ADD: return -x; break;
  case IR_ABS - IR_ADD: return fabs(x); break;
#if LJ_HASJIT
  case IR_LDEXP - IR_ADD: return ldexp(x, lj_num2int(y)); break;
  case IR_MIN - IR_ADD: return x < y ? x : y; break;
  case IR_MAX - IR_ADD: return x > y ? x : y; break;
#endif
  default: return x;
  }
}

/* -- Helper functions for generated machine code ------------------------- */

#if (LJ_HASJIT && !(LJ_TARGET_ARM || LJ_TARGET_ARM64 || LJ_TARGET_PPC)) || LJ_TARGET_MIPS
int32_t LJ_FASTCALL lj_vm_modi(int32_t a, int32_t b)
{
  uint32_t y, ua, ub;
  /* This must be checked before using this function. */
  lj_assertX(b != 0, "modulo with zero divisor");
  ua = a < 0 ? ~(uint32_t)a+1u : (uint32_t)a;
  ub = b < 0 ? ~(uint32_t)b+1u : (uint32_t)b;
  y = ua % ub;
  if (y != 0 && (a^b) < 0) y = y - ub;
  if (((int32_t)y^b) < 0) y = ~y+1u;
  return (int32_t)y;
}
#endif

#if LJ_HASJIT

#ifdef LUAJIT_NO_LOG2
double lj_vm_log2(double a)
{
  return log(a) * 1.4426950408889634074;
}
#endif

/* Computes fpm(x) for extended math functions. */
double lj_vm_foldfpm(double x, int fpm)
{
  switch (fpm) {
  case IRFPM_FLOOR: return lj_vm_floor(x);
  case IRFPM_CEIL: return lj_vm_ceil(x);
  case IRFPM_TRUNC: return lj_vm_trunc(x);
  case IRFPM_SQRT: return sqrt(x);
  case IRFPM_LOG: return log(x);
  case IRFPM_LOG2: return lj_vm_log2(x);
  default: lj_assertX(0, "bad fpm %d", fpm);
  }
  return 0;
}

#if LJ_HASFFI
int lj_vm_errno(void)
{
  return errno;
}
#endif

#endif
