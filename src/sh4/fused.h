// a * b + c rounded once, as a CPU's fused instruction gives it, for an x86-64 without one: in whatever rounding and
// denormal mode is set (MXCSR). Held to the instruction's bits by tools/fusedcheck.cpp.
#pragma once
#include <cstdint>
#include <cstring>
#include <emmintrin.h>

namespace sh4 {

inline float fused_by_hand(float a, float b, float c)
{
	// The product's exact in a double (24 bits by 24), and the sum's rounded to a double's 53. (SSE's own conversions
	// and sums: they flush denormals going in when the mode says so, which the instruction does too.)
	const __m128d z = _mm_setzero_pd();
	const __m128d p = _mm_mul_sd(_mm_cvtss_sd(z, _mm_set_ss(a)), _mm_cvtss_sd(z, _mm_set_ss(b)));
	const __m128d q = _mm_cvtss_sd(z, _mm_set_ss(c));
	__m128d s = _mm_add_sd(p, q);
	// Toward zero, twice is once: done. To nearest it isn't, so the sum's made odd when it isn't exact (the one
	// rounding to a float after it then comes out right)
	if (!(_mm_getcsr() & 0x6000)) {
		const __m128d t = _mm_sub_sd(s, p);
		const double e = _mm_cvtsd_f64(_mm_add_sd(_mm_sub_sd(p, _mm_sub_sd(s, t)), _mm_sub_sd(q, t)));
		double v = _mm_cvtsd_f64(s);
		int64_t u;
		memcpy(&u, &v, 8);
		if (e != 0 && e == e && !(u & 1)) {   // (NaN: an infinity or a NaN in it, nothing to round)
			u += (e > 0) == (v > 0) ? 1 : -1;
			memcpy(&v, &u, 8);
			s = _mm_set_sd(v);
		}
	}
	return _mm_cvtss_f32(_mm_cvtsd_ss(_mm_setzero_ps(), s));
}

} // namespace sh4
