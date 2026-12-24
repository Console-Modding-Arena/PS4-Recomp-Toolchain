// The PS4 SDK's own fma/fmaf objects (lifted from its libc.a by check.sh) against x86 FMA3, which
// is what the PC builds compute, bit for bit. fma is checked as the PS4 links it: through
// __wrap_fma (ReXGlue's src/core/fma_ps4.cpp) over the SDK's, which becomes __real_fma. The raw
// SDK fma is reported but not required to match (it has musl's pre-2024 sign-of-zero bug).
// NaN results that differ only in payload/sign are counted apart: x86's own FMA forms differ there.
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits>
#include <random>
#include <vector>
#include <immintrin.h>
extern "C" double __real_fma(double, double, double);
extern "C" double __wrap_fma(double, double, double);
extern "C" float sdk_fmaf(float, float, float);
static double hw(double a, double b, double c) { return _mm_cvtsd_f64(_mm_fmadd_sd(_mm_set_sd(a), _mm_set_sd(b), _mm_set_sd(c))); }
static float hwf(float a, float b, float c) { return _mm_cvtss_f32(_mm_fmadd_ss(_mm_set_ss(a), _mm_set_ss(b), _mm_set_ss(c))); }
template <class T, class U> U bits(T v) { U u; std::memcpy(&u, &v, sizeof u); return u; }
template <class T, class U> T from(U u) { T v; std::memcpy(&v, &u, sizeof v); return v; }

struct Tally { uint64_t n = 0, value = 0, nanbits = 0; };
template <class T, class U, class F, class H>
void one(Tally& t, T a, T b, T c, F sdk, H ref, const char* what) {
  T x = sdk(a, b, c), y = ref(a, b, c); ++t.n;
  if (bits<T, U>(x) == bits<T, U>(y)) return;
  if (std::isnan(x) && std::isnan(y)) { ++t.nanbits; return; }
  if (++t.value <= 5) std::printf("  MISMATCH %s %a*%a+%a: sdk %a hw %a\n", what, (double)a, (double)b, (double)c, (double)x, (double)y);
}
template <class T, class U, class F, class H>
Tally run(const char* name, F sdk, H ref, uint64_t random_n) {
  using L = std::numeric_limits<T>;
  std::vector<T> sp = {T(0), -T(0), L::denorm_min(), -L::denorm_min(), L::min() - L::denorm_min(), L::min(),
                       -L::min(), T(1), -T(1), std::nextafter(T(1), T(2)), std::nextafter(T(1), T(0)), T(0.5), T(3),
                       L::max(), -L::max(), L::infinity(), -L::infinity(), L::quiet_NaN(), -L::quiet_NaN(),
                       from<T, U>(U(bits<T, U>(L::quiet_NaN()) | 1)), std::sqrt(L::max()), std::sqrt(L::min()),
                       std::sqrt(L::denorm_min()), T(1) / T(3)};
  Tally t;
  for (T a : sp) for (T b : sp) for (T c : sp) one<T, U>(t, a, b, c, sdk, ref, "special");
  std::mt19937_64 r(12345);
  auto rnd_bits = [&] { return from<T, U>(U(r())); };
  auto rnd_near = [&] { std::uniform_real_distribution<T> d(-4, 4); return d(r); };
  for (uint64_t i = 0; i < random_n; ++i) {
    T a = rnd_bits(), b = rnd_bits(), c = rnd_bits();
    one<T, U>(t, a, b, c, sdk, ref, "bits");
    T p = rnd_near(), q = rnd_near();
    one<T, U>(t, p, q, -(p * q), sdk, ref, "cancel");                                     // exact residue
    one<T, U>(t, p, q, std::nextafter(-(p * q), T(0)), sdk, ref, "cancel+1");
    one<T, U>(t, p, q, rnd_near() * T(std::ldexp(1.0, -60)), sdk, ref, "tiny c");          // rounding of p*q
    one<T, U>(t, p * T(std::ldexp(1.0, L::min_exponent - 4)), q, rnd_near() * L::min(), sdk, ref, "subnormal");
    one<T, U>(t, p * T(std::ldexp(1.0, L::max_exponent - 3)), q, -rnd_near() * L::max() / 4, sdk, ref, "huge");
    // Nonzero exact results that round to zero, both signs: x*y = k*dm*(1+eps) or k*dm*(1-eps/2)
    // against z = -k*dm leaves a residue far below dm/2.
    const int denorm_exp = L::min_exponent - L::digits;  // dm = 2^denorm_exp
    T k = T(1 + r() % 1024), dm_k = std::ldexp(k, denorm_exp);
    T x = std::ldexp(k, denorm_exp + 30), s = (r() & 1) ? T(1) : T(-1);
    one<T, U>(t, s * x, std::ldexp(T(1) + L::epsilon(), -30), -s * dm_k, sdk, ref, "to zero +");
    one<T, U>(t, s * x, std::ldexp(T(1) - L::epsilon() / 2, -30), -s * dm_k, sdk, ref, "to zero -");
  }
  std::printf("%s: %llu cases, %llu value mismatches, %llu NaN-bit-only mismatches\n", name,
              (unsigned long long)t.n, (unsigned long long)t.value, (unsigned long long)t.nanbits);
  return t;
}
template <class T, class F>
double ns(F f) {
  std::vector<T> v(4096); std::mt19937_64 r(7); std::uniform_real_distribution<T> d(-2, 2);
  for (auto& x : v) x = d(r);
  volatile T sink = 0; T acc = 0; const int reps = 2000;
  auto t0 = std::chrono::steady_clock::now();
  for (int k = 0; k < reps; ++k) for (size_t i = 0; i + 2 < v.size(); ++i) acc += f(v[i], v[i + 1], v[i + 2]);
  auto t1 = std::chrono::steady_clock::now(); sink = acc;
  return std::chrono::duration<double, std::nano>(t1 - t0).count() / (reps * (v.size() - 2));
}
int main(int argc, char** argv) {
  uint64_t n = argc > 1 ? std::strtoull(argv[1], nullptr, 10) : 2000000;
  std::printf("(info, not required) ");
  run<double, uint64_t>("raw SDK fma", __real_fma, hw, n);
  Tally d = run<double, uint64_t>("PS4 fma (wrapped)", __wrap_fma, hw, n);
  Tally f = run<float, uint32_t>("PS4 fmaf", sdk_fmaf, hwf, n);
  std::printf("ns/call (this CPU): PS4 fma %.2f (raw SDK %.2f), FMA3 %.2f; PS4 fmaf %.2f, FMA3 %.2f\n",
              ns<double>(__wrap_fma), ns<double>(__real_fma), ns<double>(hw), ns<float>(sdk_fmaf),
              ns<float>(hwf));
  const bool ok = d.value == 0 && f.value == 0;
  std::printf("%s\n", ok ? "PASS: PS4 fma and fmaf match FMA3 bit for bit" : "FAIL");
  return ok ? 0 : 1;
}
