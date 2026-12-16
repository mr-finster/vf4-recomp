// src/sh4/fused.h held to the CPU's own fused instruction, bit for bit, in the modes the SH-4's FPSCR sets. For an x86-64
// with FMA3 (a Windows or Linux PC, or GitHub's: on a Mac there's none). "FUSED CHECK PASSED", or the first that differ.
//   g++ -std=c++20 -O2 -ffp-contract=off -o fusedcheck tools/fusedcheck.cpp
#include "../src/sh4/fused.h"
#include <cstdio>
#include <immintrin.h>
#include <initializer_list>
#if defined(_MSC_VER)
#define NOINLINE __declspec(noinline)
#define FMA_TARGET
#else
#define NOINLINE __attribute__((noinline))
#define FMA_TARGET __attribute__((target("fma")))
#endif
static uint64_t seed;
static uint32_t rnd() { seed ^= seed << 13; seed ^= seed >> 7; seed ^= seed << 17; return uint32_t(seed >> 16); }
static float bits(uint32_t u) { float f; memcpy(&f, &u, 4); return f; }
static uint32_t raw(float f) { uint32_t u; memcpy(&u, &f, 4); return u; }
FMA_TARGET NOINLINE static float cpu(float a, float b, float c) { return _mm_cvtss_f32(_mm_fmadd_ss(_mm_set_ss(a), _mm_set_ss(b), _mm_set_ss(c))); }
NOINLINE static float hand(float a, float b, float c) { return sh4::fused_by_hand(a, b, c); }
int main()
{
	static const uint32_t SP[] = {0, 0x80000000, 0x7F800000, 0xFF800000, 0x7FC00000, 0xFFC00000, 0x7F800001, 1, 0x80000001, 0x007FFFFF, 0x807FFFFF,
	                              0x00800000, 0x80800000, 0x00FFFFFF, 0x7F7FFFFF, 0xFF7FFFFF, 0x3F800000, 0xBF800000};
	uint64_t all = 0, bad = 0;
	for (unsigned mode : {0x1F80u, 0x7F80u, 0x9FC0u, 0xFFC0u})   // nearest or toward zero, denormals kept or flushed
		for (int kind = 0; kind < 6; kind++) {
			seed = 88172645463325252ull + kind;
			uint64_t differ = 0;
			for (int i = 0; i < 40000000; i++) {
				uint32_t a = rnd(), b = rnd(), c = rnd();
				const uint32_t k = rnd();
				if (kind == 1) a = (a & 0x807FFFFF) | (110 + a % 30) << 23, b = (b & 0x807FFFFF) | (110 + b % 30) << 23, c = (c & 0x807FFFFF) | (100 + c % 50) << 23;
				if (kind == 2) a = (a & 0x807FF000) | (110 + a % 30) << 23, b = (b & 0x807FE000) | (110 + b % 30) << 23, c = (c & 0x807FFFFF) | (90 + c % 70) << 23;
				if (kind == 3) { if (k & 1) a = SP[(k >> 4) % 18]; if (k & 2) b = SP[(k >> 10) % 18]; if (k & 4) c = SP[(k >> 16) % 18]; }
				if (kind == 4) a = (a & 0x807FFFFF) | (120 + a % 14) << 23, b = (b & 0x807FFFFF) | (120 + b % 14) << 23, c = raw(float(-double(bits(a)) * double(bits(b)))) + k % 5 - 2;
				if (kind == 5) {   // down among the denormals, or over the top
					const uint32_t e = k & 1 ? 40 + a % 30 : 180 + a % 20;
					a = (a & 0x807FFFFF) | e << 23, b = (b & 0x807FFFFF) | ((k & 1 ? 123 : 257) - e + b % 8) << 23, c = (c & 0x807FFFFF) | (k & 2 ? c % 4 : 250 + c % 5) << 23;
				}
				_mm_setcsr(mode);
				const uint32_t h = raw(hand(bits(a), bits(b), bits(c))), w = raw(cpu(bits(a), bits(b), bits(c)));
				_mm_setcsr(0x1F80);
				// (two NaNs are the same: the SH-4's is made the one it has after)
				if (h != w && !((h & 0x7FFFFFFF) > 0x7F800000 && (w & 0x7FFFFFFF) > 0x7F800000) && ++differ <= 3)
					printf("  %08x * %08x + %08x: by hand %08x, the CPU %08x\n", a, b, c, h, w);
				all++;
			}
			printf("mode %04x, kind %d: %llu differ\n", mode, kind, (unsigned long long)differ);
			bad += differ;
		}
	printf("FUSED CHECK %s (%llu sums)\n", bad ? "FAILED" : "PASSED", (unsigned long long)all);
	return bad != 0;
}
