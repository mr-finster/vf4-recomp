// Random sound scenarios for the AICA's sound generator and DSP, shared by tools/sndcheck and the local reference
// harness (docs/step2-core.md): scenario i is always the same sound RAM and the same list of operations.
//
// An operation is a register write (1 or 2 bytes), a register read, or a run of output samples. The register
// file is routed the way the AICA does it (channel registers, common registers byte by byte, the DSP's program
// and its TEMP/MEMS/MIXS window); everything here is synthetic.
//
// Both sides turn a scenario into the same stream of 32-bit words (Recorder below), and tools/sndcheck compares
// them word for word.
#pragma once
#include <cstdint>
#include <cstring>
#include <vector>

namespace sndcase {

using u8 = uint8_t;
using u16 = uint16_t;
using u32 = uint32_t;
using u64 = uint64_t;

constexpr u32 SOUND_RAM_SIZE = 8 << 20;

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
	u32 range(u32 lo, u32 hi) { return lo + below(hi - lo + 1); }
};

enum Kind : u8 { WRITE, READ, SAMPLES };

struct Op
{
	Kind kind;
	u8 size;      // 1 or 2 (WRITE, READ)
	u32 addr;     // register offset 0x0000-0x7FFF
	u32 value;    // WRITE: the value; SAMPLES: how many
};

// Sound RAM: random bytes, with some stretches of smooth 16-bit waves so filters and DSP feedback see real
// signals too
inline void fill_ram(u64 index, u8 *ram)
{
	u64 seed = mix(index ^ 0x50D5EEDull);
	for (u32 i = 0; i < SOUND_RAM_SIZE; i += 8)
	{
		u64 v = mix(seed ^ i);
		memcpy(ram + i, &v, 8);
	}
	Rng g{seed};
	for (int k = 0; k < 64; k++)
	{
		u32 base = g.below(SOUND_RAM_SIZE) & ~1u;
		u32 len = g.range(256, 16384) * 2;
		int32_t v = (int32_t)g.below(65536) - 32768, d = (int32_t)g.below(2048) - 1024;
		for (u32 a = base; a < base + len && a + 1 < SOUND_RAM_SIZE; a += 2)
		{
			v += d;
			if (v > 32767 || v < -32768) { d = -d; v += 2 * d; }
			ram[a] = (u8)v;
			ram[a + 1] = (u8)(v >> 8);
		}
	}
}

// Every scenario starts from a power-on AICA (register file cleared), so the whole state is the scenario's
struct Builder
{
	Rng g;
	std::vector<Op> &ops;
	u16 shadow[0x2000 / 2] = {};     // the channel register words as last written here
	u32 samples = 0;

	void write(u32 addr, u32 size, u32 v) { ops.push_back({WRITE, (u8)size, addr, v & (size == 1 ? 0xFF : 0xFFFF)}); }
	void read(u32 addr, u32 size) { ops.push_back({READ, (u8)size, addr & ~(size - 1), 0}); }
	void run(u32 n) { ops.push_back({SAMPLES, 0, 0, n}); samples += n; }

	// A 16-bit register written as one halfword or as two bytes in either order
	void write16(u32 addr, u32 v)
	{
		if (addr < 0x2000) shadow[addr / 2] = (u16)v;
		if (g.chance(65))
			write(addr, 2, v);
		else if (g.chance(50))
		{
			write(addr, 1, v);
			write(addr + 1, 1, v >> 8);
		}
		else
		{
			write(addr + 1, 1, v >> 8);
			write(addr, 1, v);
		}
	}
	void chreg(int c, u32 off, u32 v) { write16(c * 0x80 + off, v); }

	u32 pick_oct()
	{
		switch (g.below(5))
		{
		case 0: return g.below(16);
		case 1: return g.range(0xC, 0xF);
		case 2: return g.range(4, 7);
		default: return g.below(4);
		}
	}

	void channel_word(int c, u32 off)
	{
		u32 v = 0;
		switch (off)
		{
		case 0x00:
			v = g.below(0x80) | g.below(4) << 7 | (g.chance(60) ? 0x200 : 0) | (g.chance(10) ? 0x400 : 0)
			    | (g.chance(50) ? 0x4000 : 0);
			break;
		case 0x04: v = g.below(0x10000); break;
		case 0x08:
		case 0x0C:
		{
			// Loop points: mostly LSA < LEA, with short and long loops; sometimes LSA >= LEA
			u32 lea, lsa;
			switch (g.below(4))
			{
			case 0: lea = g.range(1, 64); break;
			case 1: lea = g.range(1, 4096); break;
			case 2: lea = g.below(0x10000); break;
			default: lea = g.range(16, 600); break;
			}
			lsa = g.chance(80) ? g.below(lea + 1) : g.below(0x10000);
			if (g.chance(5)) lsa = lea;
			shadow[(c * 0x80 + 8) / 2] = (u16)lsa;
			shadow[(c * 0x80 + 0xC) / 2] = (u16)lea;
			if (g.chance(50)) { chreg(c, 0x08, lsa); chreg(c, 0x0C, lea); }
			else { chreg(c, 0x0C, lea); chreg(c, 0x08, lsa); }
			return;
		}
		case 0x10:
			v = (g.chance(60) ? g.range(18, 31) : g.below(32)) | g.below(32) << 6 | g.below(32) << 11;
			break;
		case 0x14:
			v = g.below(32) | g.below(32) << 5 | (g.chance(50) ? 0xF : g.below(16)) << 10 | (g.chance(15) ? 0x4000 : 0);
			break;
		case 0x18: v = g.below(0x400) | pick_oct() << 11; break;
		case 0x1C:
			v = g.below(8) | g.below(4) << 3 | g.below(8) << 5 | g.below(4) << 8 | g.below(32) << 10
			    | (g.chance(25) ? 0x8000 : 0);
			if (g.chance(30)) v &= ~0xE7u;   // no LFO depth
			break;
		case 0x20: v = g.below(16) | g.below(16) << 4; break;
		case 0x24: v = g.below(32) | (g.chance(70) ? g.range(10, 15) : g.below(16)) << 8; break;
		case 0x28:
			v = g.below(32) | (g.chance(45) ? 0x20 : 0) | (g.chance(8) ? 0x40 : 0)
			    | (g.chance(60) ? g.below(32) : g.below(256)) << 8;
			if (g.chance(5)) v = (v & ~0x3Fu) | 4;
			break;
		case 0x2C: case 0x30: case 0x34: case 0x38: case 0x3C:
			v = g.chance(10) ? g.range(0x1FF8, 0x1FFF) : g.chance(50) ? g.below(0x2000) : g.range(0x400, 0x1FFF);
			break;
		case 0x40:
		case 0x44: v = g.below(32) | g.below(32) << 8; break;
		}
		chreg(c, off, v);
	}

	void configure(int c)
	{
		static const u32 offs[] = {0x00, 0x04, 0x08, 0x10, 0x14, 0x18, 0x1C, 0x20, 0x24, 0x28,
		                           0x2C, 0x30, 0x34, 0x38, 0x3C, 0x40, 0x44};
		u32 order[17];
		for (int i = 0; i < 17; i++) order[i] = offs[i];
		for (int i = 16; i > 0; i--) std::swap(order[i], order[g.below(i + 1)]);
		for (u32 off : order)
			if (g.chance(85)) channel_word(c, off);
		if (g.chance(30))
		{
			// Rarely all filter levels at the top with Q 4: the filter switches off
			for (u32 off = 0x2C; off <= 0x3C; off += 4) chreg(c, off, 0x1FF8 + g.below(8));
			chreg(c, 0x28, (shadow[(c * 0x80 + 0x28) / 2] & ~0x3Fu) | 4);
		}
	}

	// Key on/off: set or clear KYONB on some channels, then KYONEX on one of them
	void key(int nch)
	{
		int k = g.range(1, 4);
		for (int i = 0; i < k; i++)
		{
			int c = g.below(nch);
			u16 &w = shadow[c * 0x80 / 2];
			w = g.chance(75) ? (w | 0x4000) : (w & ~0x4000);
			if (g.chance(50)) write(c * 0x80 + 1, 1, w >> 8);
			else write(c * 0x80, 2, w);
		}
		int c = g.below(64);
		u16 w = shadow[c * 0x80 / 2] | 0x8000;
		switch (g.below(4))
		{
		case 0: write(c * 0x80, 1, w); break;          // KYONEX in the high byte is not reached: no key event
		case 1: write(c * 0x80 + 1, 1, w >> 8); break;
		default: write(c * 0x80, 2, w); break;
		}
	}

	u32 dsp_word(int step, int k)
	{
		if (g.chance(3)) return g.below(0x10000);
		switch (k)
		{
		case 0: return g.below(0x80) << 9 | (g.chance(45) ? 0x100 : 0) | g.below(0x80) << 1;
		case 1:
		{
			u32 ira = g.chance(45) ? 0x20 + g.below(16) : g.chance(10) ? 0x30 + g.below(4) : g.below(0x40);
			return (g.chance(50) ? 0x8000 : 0) | g.below(4) << 13 | ira << 7 | (g.chance(15) ? 0x40 : 0)
			       | g.below(32) << 1;
		}
		case 2:
			return (g.chance(30) ? 0x8000 : 0) | (g.chance(25) ? 0x4000 : 0) | (g.chance(35) ? 0x2000 : 0)
			       | (g.chance(30) ? 0x1000 : 0) | g.below(16) << 8 | (g.chance(10) ? 0x80 : 0)
			       | (g.chance(15) ? 0x40 : 0) | g.below(4) << 4 | (g.chance(15) ? 8 : 0) | (g.chance(20) ? 4 : 0)
			       | (g.chance(15) ? 2 : 0) | (g.chance(30) ? 1 : 0);
		default:
			(void)step;
			return (g.chance(5) ? 0x8000 : 0) | g.below(64) << 9 | (g.chance(25) ? 0x100 : 0)
			       | (g.chance(25) ? 0x80 : 0);
		}
	}

	void dsp_step(int s, bool zero)
	{
		for (int k = 0; k < 4; k++)
		{
			u32 v = zero ? 0 : dsp_word(s, k);
			u32 a = 0x3400 + s * 16 + k * 4;
			write16(a, v);
			if (g.chance(2)) write(a + 2, g.chance(50) ? 1 : 2, g.next());   // dropped (upper half)
		}
	}

	void dsp_program(bool clear_rest)
	{
		int len = g.chance(10) ? 0 : g.range(1, 128);
		for (int s = 0; s < len; s++)
			dsp_step(s, g.chance(12));
		if (clear_rest)
			for (int s = len; s < 128; s++) dsp_step(s, true);
	}

	void dsp_coefs()
	{
		int n = g.range(1, 128);
		for (int i = 0; i < n; i++)
		{
			u32 c = g.below(128);
			write16(0x3000 + c * 4, g.chance(50) ? g.below(0x10000) : (u32)(int)(g.below(0x2000) - 0x1000) << 3);
		}
	}

	void dsp_madrs()
	{
		int n = g.range(1, 64);
		for (int i = 0; i < n; i++)
			write16(0x3200 + g.below(64) * 4, g.chance(50) ? g.below(0x10000) : g.below(0x2000));
	}

	void ring()
	{
		write16(0x2804, g.below(0x1000) | g.below(4) << 13 | (g.chance(10) ? 0x9000 : 0));
	}

	void common()
	{
		u32 v = (g.chance(85) ? 0xF : g.below(16)) | (g.chance(6) ? 0x100 : 0) | (g.chance(8) ? 0x8000 : 0)
		        | (g.below(16) << 4);
		write16(0x2800, v);
	}

	void efvol()
	{
		for (int i = 0; i < 18; i++)
			if (g.chance(80))
				write16(0x2000 + i * 4, g.below(32) | (g.chance(70) ? g.range(8, 15) : g.below(16)) << 8);
	}

	void dsp_regs()
	{
		int n = g.range(1, 8);
		for (int i = 0; i < n; i++)
		{
			u32 a = 0x4000 + g.below(0x580);
			u32 size = g.chance(50) ? 1 : 2;
			if (size == 2) a &= ~1u;
			if (g.chance(50)) write(a, size, g.next());
			else read(a, size);
		}
	}

	void monitor(int nch)
	{
		int c = g.chance(80) ? (int)g.below(nch) : (int)g.below(64);
		if (g.chance(60)) write(0x280D, 1, c | (g.chance(10) ? 0x40 : 0));
		else write(0x280C, 2, (u32)c << 8 | g.below(256));
		int n = g.range(1, 6);
		static const u32 addrs[] = {0x2808, 0x2809, 0x2810, 0x2811, 0x2814, 0x2815, 0x280C, 0x2804};
		for (int i = 0; i < n; i++)
		{
			u32 a = addrs[g.below(8)];
			read(a, (a & 1) || g.chance(40) ? 1 : 2);
		}
	}

	void random_read()
	{
		u32 a;
		switch (g.below(5))
		{
		case 0: a = g.below(0x2000); break;
		case 1: a = 0x2000 + g.below(0x48); break;
		case 2: a = 0x2800 + g.below(0x18); break;
		case 3: a = 0x4580 + g.below(0x48); break;
		default: a = 0x3000 + g.below(0xC00); break;
		}
		read(a, g.chance(50) ? 1 : 2);
	}

	void build()
	{
		// Some scenarios use few channels (so each is heard and keyed often), others all 64
		int nch = g.chance(40) ? g.range(1, 8) : 64;
		common();
		ring();
		efvol();
		bool use_dsp = g.chance(85);
		if (use_dsp)
		{
			dsp_coefs();
			dsp_madrs();
			dsp_program(false);
		}
		for (int c = 0; c < nch; c++)
			if (g.chance(nch <= 8 ? 100 : 50)) configure(c);
		u32 target = g.range(8000, 24000);
		while (samples < target)
		{
			u32 e = g.below(100);
			if (e < 22) configure(g.below(nch));
			else if (e < 42) key(nch);
			else if (e < 52) { int c = g.below(nch); channel_word(c, 0x10 + 4 * g.below(13)); }
			else if (e < 56) channel_word(g.below(nch), 0x1C);
			else if (e < 59 && use_dsp) { for (int i = g.range(1, 8); i > 0; i--) dsp_step(g.below(128), g.chance(30)); }
			else if (e < 60) dsp_program(true);
			else if (e < 63) dsp_coefs();
			else if (e < 65) dsp_madrs();
			else if (e < 67) ring();
			else if (e < 68) common();
			else if (e < 69) efvol();
			else if (e < 75) dsp_regs();
			else if (e < 88) monitor(nch);
			else if (e < 91) random_read();
			else if (e < 93) channel_word(g.below(nch), 0x00);
			run(g.chance(4) ? g.range(500, 3000) : g.range(1, 120));
		}
	}
};

inline void make(u64 index, std::vector<Op> &ops)
{
	ops.clear();
	Builder b{Rng{mix(index * 0x2545F4914F6CDD1Dull + 0xA1CA)}, ops};
	b.build();
}

// The word stream both sides produce for a scenario:
//   each sample: left | right << 16, then a running hash of the sound RAM writes so far (low 32 bits)
//   every 64th sample of the scenario, after those: a hash of the register file (0x0000-0x45FF)
//   each read: the value read
//   at the end: a hash of all of sound RAM, and of the register file
struct Recorder
{
	std::vector<u32> words;
	u64 ram_writes = 1469598103934665603ull;
	u32 sample_count = 0;

	void ram_write(u32 addr, u16 v) { ram_writes = mix(ram_writes ^ ((u64)addr << 16 | v)); }
	static u32 hash_bytes(const u8 *p, u32 n)
	{
		u64 h = 0x1234;
		for (u32 i = 0; i < n; i += 8)
		{
			u64 v;
			memcpy(&v, p + i, 8);
			h = mix(h ^ v);
		}
		return (u32)h;
	}
	void sample(int16_t l, int16_t r, const u8 *regs)
	{
		words.push_back((u16)l | (u32)(u16)r << 16);
		words.push_back((u32)ram_writes);
		if (++sample_count % 64 == 0) words.push_back(hash_bytes(regs, 0x4600));
	}
	void read(u32 v) { words.push_back(v); }
	void end(const u8 *ram, const u8 *regs)
	{
		words.push_back(hash_bytes(ram, SOUND_RAM_SIZE));
		words.push_back(hash_bytes(regs, 0x4600));
	}
};

} // namespace sndcase
