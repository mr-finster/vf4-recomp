// Random single-instruction test cases for the ARM7, shared by tools/armcheck and the local reference harness
// (docs/step2-core.md): case i is always the same machine state, instruction and memory.
//
// The memory is a function of the address (plus anything the instruction writes): sound RAM below 0x800000 with
// the reference's masking and rotation, and the registers above it, which answer 16 bits at most. Every write is
// logged.
#pragma once
#include <cstdint>
#include <cstring>
#include <vector>

namespace armcase {

using u8 = uint8_t;
using u16 = uint16_t;
using u32 = uint32_t;
using u64 = uint64_t;

inline u64 mix(u64 x)
{
	x += 0x9E3779B97F4A7C15ull;
	x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ull;
	x = (x ^ (x >> 27)) * 0x94D049BB133111EBull;
	return x ^ (x >> 31);
}

struct Rng
{
	u64 s;
	u32 next() { s = mix(s); return (u32)(s >> 16); }
	u32 below(u32 n) { return next() % n; }
	bool chance(u32 percent) { return below(100) < percent; }
};

constexpr int NREG = 50;
constexpr int MAX_WRITES = 16;
// Record: registers, mode, IRQ enable, FIQ enable, running, ticks, write count, then writes (address | size << 28,
// value) -- 50 + 6 + 32 words
constexpr int REC_WORDS = NREG + 6 + MAX_WRITES * 2;

struct Case
{
	u32 r[NREG];
	int mode;
	bool irq, fiq, line;
	u32 op;
	u64 mem_seed;
};

const int modes[7] = {0x10, 0x11, 0x12, 0x13, 0x17, 0x1B, 0x1F};

inline u32 rand_reg(Rng &g)
{
	switch (g.below(6))
	{
	case 0: return g.below(64);                          // shift amounts, small counts
	case 1: return g.next() & 0x7FFFFF;                  // sound RAM addresses
	case 2: return 0x800000 | (g.next() & 0x7FFF);       // register addresses
	case 3: return 0xFFFFFFFF - g.below(4);
	default: return g.next();
	}
}

inline u32 rand_psr(Rng &g)
{
	u32 v = g.next() & 0xF00000C0;
	v |= g.chance(85) ? (u32)modes[g.below(7)] : (g.next() & 0x1F);
	return v;
}

inline void make(u64 index, Case &c)
{
	Rng g{index * 0x2545F4914F6CDD1Dull + 0x51ED270B};
	memset(&c, 0, sizeof c);
	for (int i = 0; i < 15; i++) c.r[i] = rand_reg(g);
	for (int i = 18; i <= 44; i++) c.r[i] = rand_reg(g);
	for (int i : {17, 20, 30, 33, 36, 44}) c.r[i] = rand_psr(g);
	c.mode = modes[g.below(7)];
	c.irq = g.chance(50);
	c.fiq = g.chance(50);
	c.line = g.chance(30);
	c.r[45] = g.next() & 0xF0000000;
	u32 pc = g.next() & 0x7FFFFC;
	c.r[46] = pc;
	c.r[15] = pc + 8;
	// The CPSR word as the reference keeps it (its F bit may be stale)
	c.r[16] = (g.next() & 0x40) | (c.r[45] & 0xF0000000) | (c.fiq ? 0 : 0x40) | (c.irq ? 0 : 0x80) | (u32)c.mode;
	c.r[47] = c.line && c.fiq;
	c.mem_seed = mix(index ^ 0xA5A5A5A5ull);

	// The instruction: a random class, then random fields, with the PC and small register numbers favoured
	u32 op = g.next();
	u32 cls = g.below(16);
	if (cls < 4) op = (op & ~0x0E000000u) | 0x00000000;           // data processing (register), multiplies, PSR
	else if (cls < 6) op = (op & ~0x0E000000u) | 0x02000000;      // data processing (immediate)
	else if (cls < 8) op = (op & ~0x0E000000u) | 0x04000000;      // load/store immediate
	else if (cls < 9) op = (op & ~0x0E000010u) | 0x06000000;      // load/store register
	else if (cls < 11) op = (op & ~0x0E000000u) | 0x08000000;     // block transfers
	else if (cls < 12) op = (op & ~0x0E000000u) | 0x0A000000;     // branches
	else if (cls < 13) op = (op & ~0x0F0000F0u) | (g.chance(50) ? 0x00000090u : 0x00800090u);   // multiplies
	else if (cls < 14) op = (op & ~0x0E000090u) | 0x00000090u;    // swaps and halfword transfers
	else if (cls < 15) op = (op & ~0x0FB000F0u) | 0x01000000u | (g.below(4) << 21);   // MRS, MSR
	if (g.chance(75)) op = (op & 0x0FFFFFFF) | 0xE0000000;
	for (int sh : {0, 8, 12, 16})
		if (g.chance(12))
			op = (op & ~(15u << sh)) | (15u << sh);
	if ((op & 0x0E000000) == 0x08000000 && g.chance(50))
		op &= ~0x7F00u;                                           // shorter register lists
	c.op = op;
}

// The memory both sides see
struct Memory
{
	u64 seed = 0;
	std::vector<std::pair<u32, u8>> written;
	u32 nwrites = 0;
	u32 log[MAX_WRITES * 2] = {};

	u8 ram_byte(u32 a)
	{
		for (size_t i = written.size(); i-- > 0;)
			if (written[i].first == a) return written[i].second;
		return (u8)(mix(seed ^ (a & ~3u)) >> ((a & 3) * 8));
	}
	u32 reg_value(u32 a) { return (u32)mix(seed ^ 0x123456789ull ^ a) & 0xFFFF; }
	void note(u32 addr, u32 size, u32 v)
	{
		if (nwrites < MAX_WRITES)
		{
			log[nwrites * 2] = addr | (size << 28);
			log[nwrites * 2 + 1] = v;
		}
		nwrites++;
	}

	template <class T> T read(u32 addr)
	{
		addr &= 0x00FFFFFF;
		if (addr < 0x800000)
		{
			u32 a = addr & (0x7FFFFF - (sizeof(T) - 1));
			u32 v = 0;
			for (u32 i = 0; i < sizeof(T); i++) v |= (u32)ram_byte(a + i) << (i * 8);
			if (sizeof(T) == 4 && (addr & 3))
			{
				u32 sf = (addr & 3) * 8;
				v = (v >> sf) | (v << (32 - sf));
			}
			return (T)v;
		}
		u32 h = reg_value(addr & 0x7FFF);
		return sizeof(T) == 1 ? (T)(u8)h : (T)(u16)h;
	}
	template <class T> void write(u32 addr, T v)
	{
		addr &= 0x00FFFFFF;
		if (addr < 0x800000)
		{
			u32 a = addr & (0x7FFFFF - (sizeof(T) - 1));
			for (u32 i = 0; i < sizeof(T); i++) written.push_back({a + i, (u8)((u32)v >> (i * 8))});
			note(a, sizeof(T), (u32)v);
			return;
		}
		note(0x800000 | (addr & 0x7FFF), sizeof(T), sizeof(T) == 4 ? (u16)v : (u32)v);
	}
};

} // namespace armcase
