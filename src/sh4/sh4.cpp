// The SH-4 interpreter. See sh4.h for what it follows; every place where the reference (Flycast's interpreter at
// tools/ref/FLYCAST_COMMIT) differs from the SH7750 manual is marked "Reference:".
//
// Floating point is done in the host's float and double, with the host's rounding and denormal mode set from FPSCR
// the way the reference sets it (host_fp_mode). On ARM64 that gives the reference's results bit for bit, NaNs
// included. Reference: the host's default-NaN mode is on, so every NaN result is the host's default NaN
// (0x7FC00000 / 0x7FF8000000000000 on ARM64), not the SH-4's. Other hosts will need these made in software, as
// VF3's core does for the PowerPC.
#include "sh4.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <utility>

#if defined(__aarch64__)
#define SH4_HOST_ARM64 1
#elif defined(__x86_64__) || defined(_M_X64)
#define SH4_HOST_X64 1
#include <immintrin.h>
#include "fused.h"
#endif

namespace sh4 {

namespace {

// (SLICE, the cycles per slice: sh4.h's)

// INTEVT/EXPEVT codes
enum : u32
{
	EX_ADDRESS_READ = 0xE0, EX_ADDRESS_WRITE = 0x100, EX_TRAP = 0x160, EX_ILLEGAL = 0x180, EX_SLOT_ILLEGAL = 0x1A0,
	EX_FPU_DISABLED = 0x800, EX_SLOT_FPU_DISABLED = 0x820,
};

// Per source: the INTEVT code, the priority register (0 fixed, 1 IPRA, 2 IPRB, 3 IPRC) and the field's shift.
// Reference: DMTE1 gives 0x680 (the manual has 0x660), and REF_ROVI takes its level from IPRA bits 8-11.
// Reference: the IRL lines have fixed levels: IRL 9 is level 6, IRL 11 level 4, IRL 13 level 2 (0x0246).
struct Source { u32 evt; int reg, shift; };
const Source sources[IRQ_COUNT] = {
	{0x320, 0, 0}, {0x360, 0, 4}, {0x3A0, 0, 8},                    // IRL 9, 11, 13
	{0x600, 3, 0}, {0x620, 3, 12},                                  // HUDI, GPIO
	{0x640, 3, 8}, {0x680, 3, 8}, {0x680, 3, 8}, {0x6A0, 3, 8}, {0x6C0, 3, 8},   // DMAC
	{0x400, 1, 12}, {0x420, 1, 8}, {0x440, 1, 4}, {0x460, 1, 4},    // TMU0-2, TICPI2
	{0x480, 1, 0}, {0x4A0, 1, 0}, {0x4C0, 1, 0},                    // RTC
	{0x4E0, 2, 4}, {0x500, 2, 4}, {0x520, 2, 4}, {0x540, 2, 4},     // SCI
	{0x700, 3, 4}, {0x720, 3, 4}, {0x740, 3, 4}, {0x760, 3, 4},     // SCIF
	{0x560, 2, 12},                                                 // WDT
	{0x580, 2, 8}, {0x5A0, 1, 8},                                   // REF
};
constexpr u32 IRL_LEVELS = 0x0246;

// An exception raised inside an instruction (address error, illegal instruction, FPU disabled)
struct Raise { u32 epc, evt; };

using s8 = int8_t;
using s16 = int16_t;

inline u32 n_of(u16 op) { return (op >> 8) & 15; }
inline u32 m_of(u16 op) { return (op >> 4) & 15; }
inline s32 simm8(u16 op) { return (s8)(op & 0xFF); }
inline s32 simm12(u16 op) { return ((s32)(op << 20)) >> 20; }

inline u32 fbits(float f) { u32 u; memcpy(&u, &f, 4); return u; }
inline float bitsf(u32 u) { float f; memcpy(&f, &u, 4); return f; }

} // namespace

// ---------------------------------------------------------------------------------------------------------------
// Registers

void Cpu::host_fp_mode()
{
#if SH4_HOST_ARM64
	// As the reference: keep only FPCR bits 26 (AHP) and 19, then default NaN on, round to zero for RM=1,
	// flush-to-zero for DN=1.
	u64 on = 0x02000000;
	if ((s.fpscr & FPSCR_RM) == 1)
		on |= 3ull << 22;
	if (s.fpscr & FPSCR_DN)
		on |= 1ull << 24;
	u64 fpcr;
	asm volatile("mrs %0, fpcr" : "=r"(fpcr));
	fpcr = (fpcr & 0x04080000) | on;
	asm volatile("msr fpcr, %0" : : "r"(fpcr));
#elif SH4_HOST_X64
	// x86-64's SSE, as the same: round to zero for RM=1 (MXCSR's RC, bits 13-14), and for DN=1 flush-to-zero both ways
	// (FTZ, bit 15, the results; DAZ, bit 6, the inputs: ARM's FZ is both); exceptions masked, as ever. SSE has no
	// default-NaN mode: a NaN comes out as the input's (quieted) or, made by an invalid operation, as 0xFFC00000 where
	// ARM gives 0x7FC00000 (checked against the reference's runs: docs/step3-recompiler.md).
	unsigned m = 0x1F80;
	if ((s.fpscr & FPSCR_RM) == 1)
		m |= 0x6000;
	if (s.fpscr & FPSCR_DN)
		m |= 0x8040;
	_mm_setcsr(m);
#endif
}

void Cpu::set_fpscr(u32 v)
{
	// Reference: the cause field (bits 12-17) is cleared on every FPSCR write
	s.fpscr = v & ~0x3F000u;
	u32 fr = (s.fpscr & FPSCR_FR) ? 1 : 0;
	if (fr != old_fr)
	{
		float t[16];
		memcpy(t, s.fr, sizeof t);
		memcpy(s.fr, s.xf, sizeof t);
		memcpy(s.xf, t, sizeof t);
	}
	old_fr = fr;
	host_fp_mode();
}

void Cpu::set_sr(u32 v)
{
	s.sr = v & SR_MASK;
	s.t = v & 1;
	// The r[] array holds bank 1 when MD and RB are both set (the reference's UpdateSR)
	u32 want = ((s.sr & SR_MD) && (s.sr & SR_RB)) ? 1 : 0;
	if (want != old_sr_rb_md)
	{
		u32 t[8];
		memcpy(t, s.r, sizeof t);
		memcpy(s.r, s.r_bank, sizeof t);
		memcpy(s.r_bank, t, sizeof t);
	}
	old_sr_rb_md = want;
}

// ---------------------------------------------------------------------------------------------------------------
// The interrupt controller: sources sorted by level into a bit vector, highest bit wins (the reference's form)

void Cpu::rebuild_irq_table()
{
	u32 pend = s.irq_pend, mask = s.irq_mask;
	s.irq_pend = s.irq_mask = 0;
	int cnt = 0;
	for (int level = 0; level < 16; level++)
	{
		for (int i = 0; i < IRQ_COUNT; i++)
		{
			const Source &src = sources[i];
			u32 reg = src.reg == 0 ? IRL_LEVELS : src.reg == 1 ? s.ipra : src.reg == 2 ? s.iprb : s.iprc;
			if ((int)((reg >> src.shift) & 15) != level)
				continue;
			s.irq_evt[cnt] = src.evt;
			u32 p = s.irq_bit[i] & pend, m = s.irq_bit[i] & mask;
			s.irq_bit[i] = 1u << cnt;
			if (p) s.irq_pend |= s.irq_bit[i];
			if (m) s.irq_mask |= s.irq_bit[i];
			cnt++;
		}
		s.level_bits[level] = (u32)((1ull << cnt) - 1);
	}
	sr_decode();
}

bool Cpu::sr_decode()
{
	s.srimask = (s.sr & SR_BL) ? 0 : ~s.level_bits[(s.sr & SR_IMASK) >> 4];
	s.interrupt_pend = s.irq_pend & s.irq_mask & s.srimask;
	return s.interrupt_pend != 0;
}

void Cpu::setPending(Irq i, bool on)
{
	if (on) s.irq_pend |= s.irq_bit[i]; else s.irq_pend &= ~s.irq_bit[i];
	s.interrupt_pend = s.irq_pend & s.irq_mask & s.srimask;
}

void Cpu::setMasked(Irq i, bool masked)
{
	// The reference's "mask" vector holds the sources that are allowed
	if (masked) s.irq_mask &= ~s.irq_bit[i]; else s.irq_mask |= s.irq_bit[i];
	s.interrupt_pend = s.irq_pend & s.irq_mask & s.srimask;
}

void Cpu::setPriorities(u32 ipra, u32 iprb, u32 iprc)
{
	s.ipra = ipra & 0xFFFF;
	s.iprb = iprb & 0xFFFF;
	s.iprc = iprc & 0xFFFF;
	rebuild_irq_table();
}

bool Cpu::take_interrupt()
{
	if (!s.interrupt_pend)
		return false;
	int bit = 31 - __builtin_clz(s.interrupt_pend);
	s.intevt = s.irq_evt[bit];
	s.ssr = sr_full();
	s.spc = s.pc;
	s.sgr = s.r[15];
	set_sr(sr_full() | SR_BL | SR_MD | SR_RB);
	sr_decode();
	s.pc = s.vbr + 0x600;
	return true;
}

void Cpu::exception(u32 epc, u32 evt)
{
	s.expevt = evt;
	s.ssr = sr_full();
	s.spc = epc;
	s.sgr = s.r[15];
	set_sr(sr_full() | SR_BL | SR_MD | SR_RB);
	sr_decode();
	s.pc = s.vbr + 0x100;
	// Reference: an exception costs 5 more cycles (pipeline drain)
	s.cycle_counter -= 5;
}

// ---------------------------------------------------------------------------------------------------------------
// Reset and the run loop

void Cpu::reset()
{
	u32 ipra = 0, iprb = 0, iprc = 0;
	s = State{};
	old_sr_rb_md = 0;
	old_fr = 0;
	s.pc = 0xA0000000;
	set_sr(0x700000F0);
	s.fpscr = 0x00040001;
	old_fr = 0;
	host_fp_mode();
	s.cycle_counter = SLICE;
	s.last_unit = CO;
	s.mem_ops = 0;
	// interrupt controller: nothing pending, nothing masked, every source at its own bit
	s.irq_pend = 0;
	s.irq_mask = 0xFFFFFFFF;
	s.srimask = 0;
	for (int i = 0; i < IRQ_COUNT; i++)
		s.irq_bit[i] = 1u << i;
	setPriorities(ipra, iprb, iprc);
}

void Cpu::stop()
{
	// Reference: stopping zeroes the slice's cycle counter, so the slice ends after the current instruction
	running_ = false;
	s.cycle_counter = 0;
}

void Cpu::slice_end()
{
	s.cycle_counter += SLICE;
	bus->sliceEnd();
	if (s.interrupt_pend)
		take_interrupt();
}

void Cpu::run()
{
	running_ = true;
	host_fp_mode();
	do
	{
		do
		{
			if (rec && rec->run(*this))
				continue;
			u32 pc = s.pc;
			try
			{
				if (pc & 1)
					throw Raise{pc, EX_ADDRESS_READ};
				s.pc = pc + 2;
				u16 op;
				if (ram && in_ram(pc)) memcpy(&op, &ram[pc & 0x1FFFFFF], 2);
				else op = bus->fetch16(pc);
				exec(op);
			}
			catch (const Raise &e)
			{
				exception(e.epc, e.evt);
			}
		} while (s.cycle_counter > 0);
		slice_end();
	} while (running_);
}

void Cpu::step_handler(u32 pc, u16 op)
{
	try
	{
		if (pc & 1)
			throw Raise{pc, EX_ADDRESS_READ};
		s.pc = pc + 2;
		exec(op);
	}
	catch (const Raise &e)
	{
		exception(e.epc, e.evt);
	}
}

// The cost of one instruction (the reference's Sh4Cycles::countCycles)
int Cpu::cost(u16 op)
{
	const OpTiming &i = op_timing[op];
	int c = 0;
	// Reference: the first three memory instructions after a reset cost 2 more each. The count is a 32-bit signed
	// int that is never reset, so after 2^31 memory instructions it wraps to negative and every memory instruction
	// costs 2 more for the next 2^31 (first seen at instruction 5,291,237,396, field 1091 of the attract).
	// The reference's compiler turned "++count < 4" into "count++ < 3" (signed overflow being undefined), so the
	// test is on the count before the increment: the first wrapped value (INT_MIN) is not charged, the rest are.
	if (i.memop)
	{
		int before = s.mem_ops;
		s.mem_ops = (int)((uint32_t)s.mem_ops + 1);
		if (before < 3)
			c = 2;
	}
	if (s.last_unit == CO || i.unit == CO || (s.last_unit == i.unit && s.last_unit != MT))
	{
		s.last_unit = i.unit;
		c += i.issue;
	}
	else
		s.last_unit = CO;   // paired: costs nothing, and the next one can't pair
	return c;
}

void Cpu::exec(u16 op)
{
	if (on_exec)
		on_exec(on_exec_ctx, s.pc - 2, op);
	const OpTiming &i = op_timing[op];
	if (i.fp && (s.sr & SR_FD))
		throw Raise{s.pc - 2, EX_FPU_DISABLED};
	this->op(op);
	s.cycle_counter -= cost(op);
	s.instructions++;
	// The reference records the PC after the instruction, less 2: for a branch, its target less 2
	if (trace)
		trace(trace_ctx, s, s.pc - 2, op);
}

void Cpu::delay_slot()
{
	u32 pc = s.pc;
	try
	{
		s.pc = pc + 2;
		exec(bus->fetch16(pc));
	}
	catch (Raise &e)
	{
		e.epc -= 2;
		if (e.evt == EX_FPU_DISABLED) e.evt = EX_SLOT_FPU_DISABLED;
		else if (e.evt == EX_ILLEGAL) e.evt = EX_SLOT_ILLEGAL;
		throw;
	}
}

// ---------------------------------------------------------------------------------------------------------------
// Instructions

#define R(x) s.r[x]

void Cpu::op(u16 op)
{
	const u32 n = n_of(op), m = m_of(op);
	Bus &b = *bus;
	u8 *mem = ram;
	auto W = [&](u32 a, u32 size, bool write, u32 v) { if (watch) watch(watch_ctx, a, size, write, v); };
	auto rd8 = [&](u32 a) -> u8 { W(a, 1, false, 0); if (mem && in_ram(a)) return mem[a & 0x1FFFFFF]; return b.read8(a); };
	auto rd16 = [&](u32 a) -> u16 {
		W(a, 2, false, 0);
		if (mem && in_ram(a)) { u16 v; memcpy(&v, &mem[a & 0x1FFFFFF], 2); return v; }
		return b.read16(a);
	};
	auto rd32 = [&](u32 a) -> u32 {
		W(a, 4, false, 0);
		if (mem && in_ram(a)) { u32 v; memcpy(&v, &mem[a & 0x1FFFFFF], 4); return v; }
		return b.read32(a);
	};
	auto wr8 = [&](u32 a, u32 v) {
		W(a, 1, true, v & 0xFF);
		if (mem && in_ram(a)) { mem[a & 0x1FFFFFF] = (u8)v; if (rec) ram_written(a, 1); }
		else b.write8(a, (u8)v);
	};
	auto wr16 = [&](u32 a, u32 v) {
		W(a, 2, true, v & 0xFFFF);
		if (mem && in_ram(a)) { u16 x = (u16)v; memcpy(&mem[a & 0x1FFFFFF], &x, 2); if (rec) ram_written(a, 2); }
		else b.write16(a, (u16)v);
	};
	auto wr32 = [&](u32 a, u32 v) {
		W(a, 4, true, v);
		if (mem && in_ram(a)) { memcpy(&mem[a & 0x1FFFFFF], &v, 4); if (rec) ram_written(a, 4); }
		else b.write32(a, v);
	};
	auto T = [&](bool v) { s.t = v ? 1 : 0; };

	switch (op >> 12)
	{
	case 0x0:
		switch (op & 0xF)
		{
		case 0x2:
			if (op & 0x80) { R(n) = s.r_bank[(op >> 4) & 7]; return; }
			switch ((op >> 4) & 0xF)
			{
			case 0: R(n) = sr_full(); return;
			case 1: R(n) = s.gbr; return;
			case 2: R(n) = s.vbr; return;
			case 3: R(n) = s.ssr; return;
			case 4: R(n) = s.spc; return;
			}
			break;
		case 0x3:
			switch ((op >> 4) & 0xF)
			{
			case 0x0: { u32 npc = R(n) + s.pc + 2, npr = s.pc + 2; delay_slot(); s.pr = npr; s.pc = npc; return; }  // bsrf
			case 0x2: { u32 npc = R(n) + s.pc + 2; delay_slot(); s.pc = npc; return; }                              // braf
			case 0x8:                                                                                                // pref
				if ((R(n) >> 26) == 0x38)
					b.storeQueue(R(n), s.sq[(R(n) >> 5) & 1]);
				return;
			case 0x9: case 0xA: case 0xB: return;                                                                  // ocbi/ocbp/ocbwb
			case 0xC: wr32(R(n), R(0)); return;                                                                      // movca.l
			}
			break;
		case 0x4: wr8(R(0) + R(n), R(m)); return;
		case 0x5: wr16(R(0) + R(n), R(m)); return;
		case 0x6: wr32(R(0) + R(n), R(m)); return;
		case 0x7: s.macl = (u32)((s32)R(n) * (s32)R(m)); return;
		case 0x8:
			switch (op)
			{
			case 0x0008: s.t = 0; return;
			case 0x0018: s.t = 1; return;
			case 0x0028: s.mach = s.macl = 0; return;
			case 0x0038: return;   // ldtlb: the MMU is never on in VF4
			case 0x0048: s.sr &= ~SR_S; return;
			case 0x0058: s.sr |= SR_S; return;
			}
			break;
		case 0x9:
			if (op == 0x0009) return;
			if (op == 0x0019) { s.sr &= ~(SR_Q | SR_M); s.t = 0; return; }
			if ((op & 0xFF) == 0x29) { R(n) = s.t; return; }
			break;
		case 0xA:
			switch ((op >> 4) & 0xF)
			{
			case 0x0: R(n) = s.mach; return;
			case 0x1: R(n) = s.macl; return;
			case 0x2: R(n) = s.pr; return;
			case 0x3: R(n) = s.sgr; return;
			case 0x5: R(n) = s.fpul; return;
			case 0x6: R(n) = s.fpscr; return;
			case 0xF: R(n) = s.dbr; return;
			}
			break;
		case 0xB:
			if (op == 0x000B) { u32 npc = s.pr; delay_slot(); s.pc = npc; return; }   // rts
			if (op == 0x001B)                                                       // sleep
			{
				// Reference: run slice ends (without refilling the cycle counter) until an interrupt is taken, at
				// most 1,002 times; if none comes, the sleep runs again
				for (int i = 0;; i++)
				{
					bus->sliceEnd();
					if (s.interrupt_pend && take_interrupt())
						return;
					if (i >= 1001) { s.pc -= 2; return; }
				}
			}
			if (op == 0x002B)                                                       // rte
			{
				// Reference: the delay slot runs with SR = SSR but the register bank not yet switched; the
				// switch and an interrupt check follow it.
				u32 npc = s.spc;
				u32 pc = s.pc;
				s.pc = pc + 2;
				u16 slot = b.fetch16(pc);
				s.sr = s.ssr & SR_MASK;
				s.t = s.ssr & 1;
				exec(slot);
				s.pc = npc;
				set_sr(sr_full());
				if (sr_decode())
					take_interrupt();
				return;
			}
			break;
		case 0xC: R(n) = (s32)(s8)rd8(R(0) + R(m)); return;
		case 0xD: R(n) = (s32)(s16)rd16(R(0) + R(m)); return;
		case 0xE: R(n) = rd32(R(0) + R(m)); return;
		case 0xF:                                                                   // mac.l
		{
			s32 rm = (s32)rd32(R(m));
			s32 rn = (s32)rd32(R(n) + (n == m ? 4 : 0));
			R(m) += 4;
			R(n) += 4;
			u64 mac = ((u64)s.mach << 32 | s.macl) + (u64)((s64)rm * (s64)rn);
			s.mach = (u32)(mac >> 32);
			s.macl = (u32)mac;
			return;
		}
		}
		if (op == 0x0000) return;   // Reference: runs as a nop
		break;

	case 0x1: wr32(R(n) + (op & 0xF) * 4, R(m)); return;

	case 0x2:
		switch (op & 0xF)
		{
		case 0x0: wr8(R(n), R(m)); return;
		case 0x1: wr16(R(n), R(m)); return;
		case 0x2: wr32(R(n), R(m)); return;
		case 0x4: { u32 a = R(n) - 1; wr8(a, R(m)); R(n) = a; return; }
		case 0x5: { u32 a = R(n) - 2; wr16(a, R(m)); R(n) = a; return; }
		case 0x6: { u32 a = R(n) - 4; wr32(a, R(m)); R(n) = a; return; }
		case 0x7:
		{
			u32 q = R(n) >> 31, mm = R(m) >> 31;
			s.sr = (s.sr & ~(SR_Q | SR_M)) | (q ? SR_Q : 0) | (mm ? SR_M : 0);
			s.t = q ^ mm;
			return;
		}
		case 0x8: T((R(n) & R(m)) == 0); return;
		case 0x9: R(n) &= R(m); return;
		case 0xA: R(n) ^= R(m); return;
		case 0xB: R(n) |= R(m); return;
		case 0xC:
		{
			u32 x = R(n) ^ R(m);
			T(!(x & 0xFF000000) || !(x & 0xFF0000) || !(x & 0xFF00) || !(x & 0xFF));
			return;
		}
		case 0xD: R(n) = (R(n) >> 16) | (R(m) << 16); return;
		case 0xE: s.macl = (u32)((u16)R(n)) * (u32)((u16)R(m)); return;
		case 0xF: s.macl = (u32)((s32)(s16)R(n) * (s32)(s16)R(m)); return;
		}
		break;

	case 0x3:
		switch (op & 0xF)
		{
		case 0x0: T(R(n) == R(m)); return;
		case 0x2: T(R(n) >= R(m)); return;
		case 0x3: T((s32)R(n) >= (s32)R(m)); return;
		case 0x4:                                                                   // div1
		{
			u32 old_q = (s.sr & SR_Q) ? 1 : 0, mbit = (s.sr & SR_M) ? 1 : 0;
			u32 q = R(n) >> 31;
			u32 old_rm = R(m);
			R(n) = (R(n) << 1) | s.t;
			u32 old_rn = R(n);
			if (old_q == 0)
			{
				if (mbit == 0) { R(n) -= old_rm; q = q ^ (R(n) > old_rn); }
				else { R(n) += old_rm; q = !q ^ (R(n) < old_rn); }
			}
			else
			{
				if (mbit == 0) { R(n) += old_rm; q = q ^ (R(n) < old_rn); }
				else { R(n) -= old_rm; q = !q ^ (R(n) > old_rn); }
			}
			q &= 1;
			s.sr = (s.sr & ~SR_Q) | (q ? SR_Q : 0);
			s.t = (q == mbit) ? 1 : 0;
			return;
		}
		case 0x5: { u64 r = (u64)R(n) * (u64)R(m); s.mach = (u32)(r >> 32); s.macl = (u32)r; return; }
		case 0x6: T(R(n) > R(m)); return;
		case 0x7: T((s32)R(n) > (s32)R(m)); return;
		case 0x8: R(n) -= R(m); return;
		case 0xA:
		{
			u32 a = R(n), bb = R(m);
			u32 tmp1 = a - bb, tmp0 = a;
			R(n) = tmp1 - s.t;
			s.t = (tmp0 < tmp1) || (tmp1 < R(n)) ? 1 : 0;
			return;
		}
		case 0xB:
		{
			s64 r = (s64)(s32)R(n) - (s64)(s32)R(m);
			R(n) = (u32)r;
			T(r != (s32)r);
			return;
		}
		case 0xC: R(n) += R(m); return;
		case 0xD: { s64 r = (s64)(s32)R(n) * (s64)(s32)R(m); s.mach = (u32)((u64)r >> 32); s.macl = (u32)r; return; }
		case 0xE:
		{
			u32 tmp1 = R(n) + R(m), tmp0 = R(n);
			R(n) = tmp1 + s.t;
			s.t = (tmp0 > tmp1) || (tmp1 > R(n)) ? 1 : 0;
			return;
		}
		case 0xF:
		{
			s64 r = (s64)(s32)R(n) + (s64)(s32)R(m);
			R(n) = (u32)r;
			T(r != (s32)r);
			return;
		}
		}
		break;

	case 0x4:
		switch (op & 0xFF)
		{
		case 0x00: s.t = R(n) >> 31; R(n) <<= 1; return;
		case 0x10: R(n)--; T(R(n) == 0); return;
		case 0x20: s.t = R(n) >> 31; R(n) <<= 1; return;
		case 0x01: s.t = R(n) & 1; R(n) >>= 1; return;
		case 0x11: T((s32)R(n) >= 0); return;
		case 0x21: s.t = R(n) & 1; R(n) = (u32)((s32)R(n) >> 1); return;
		case 0x02: { u32 a = R(n) - 4; wr32(a, s.mach); R(n) = a; return; }
		case 0x12: { u32 a = R(n) - 4; wr32(a, s.macl); R(n) = a; return; }
		case 0x22: { u32 a = R(n) - 4; wr32(a, s.pr); R(n) = a; return; }
		case 0x32: { u32 a = R(n) - 4; wr32(a, s.sgr); R(n) = a; return; }
		case 0x52: { u32 a = R(n) - 4; wr32(a, s.fpul); R(n) = a; return; }
		case 0x62: { u32 a = R(n) - 4; wr32(a, s.fpscr); R(n) = a; return; }
		case 0xF2: { u32 a = R(n) - 4; wr32(a, s.dbr); R(n) = a; return; }
		case 0x03: { u32 a = R(n) - 4; wr32(a, sr_full()); R(n) = a; return; }
		case 0x13: { u32 a = R(n) - 4; wr32(a, s.gbr); R(n) = a; return; }
		case 0x23: { u32 a = R(n) - 4; wr32(a, s.vbr); R(n) = a; return; }
		case 0x33: { u32 a = R(n) - 4; wr32(a, s.ssr); R(n) = a; return; }
		case 0x43: { u32 a = R(n) - 4; wr32(a, s.spc); R(n) = a; return; }
		case 0x04: s.t = R(n) >> 31; R(n) = (R(n) << 1) | s.t; return;
		case 0x24: { u32 t = R(n) >> 31; R(n) = (R(n) << 1) | s.t; s.t = t; return; }
		case 0x05: s.t = R(n) & 1; R(n) = (R(n) >> 1) | (s.t << 31); return;
		case 0x15: T((s32)R(n) > 0); return;
		case 0x25: { u32 t = R(n) & 1; R(n) = (R(n) >> 1) | (s.t << 31); s.t = t; return; }
		case 0x06: s.mach = rd32(R(n)); R(n) += 4; return;
		case 0x16: s.macl = rd32(R(n)); R(n) += 4; return;
		case 0x26: s.pr = rd32(R(n)); R(n) += 4; return;
		case 0x36: s.sgr = rd32(R(n)); R(n) += 4; return;
		case 0x56: s.fpul = rd32(R(n)); R(n) += 4; return;
		case 0x66: { u32 v = rd32(R(n)); set_fpscr(v); R(n) += 4; return; }
		case 0xF6: s.dbr = rd32(R(n)); R(n) += 4; return;
		case 0x07:
		{
			u32 v = rd32(R(n));
			// Reference: SR is set before Rn moves on, and the bank switch happens after (so a bank-0 Rn is
			// incremented in whichever bank is now in r[])
			s.sr = v & SR_MASK; s.t = v & 1;
			R(n) += 4;
			set_sr(sr_full());
			if (sr_decode())
				take_interrupt();
			return;
		}
		case 0x17: s.gbr = rd32(R(n)); R(n) += 4; return;
		case 0x27: s.vbr = rd32(R(n)); R(n) += 4; return;
		case 0x37: s.ssr = rd32(R(n)); R(n) += 4; return;
		case 0x47: s.spc = rd32(R(n)); R(n) += 4; return;
		case 0x08: R(n) <<= 2; return;
		case 0x18: R(n) <<= 8; return;
		case 0x28: R(n) <<= 16; return;
		case 0x09: R(n) >>= 2; return;
		case 0x19: R(n) >>= 8; return;
		case 0x29: R(n) >>= 16; return;
		case 0x0A: s.mach = R(n); return;
		case 0x1A: s.macl = R(n); return;
		case 0x2A: s.pr = R(n); return;
		case 0x3A: s.sgr = R(n); return;
		case 0x5A: s.fpul = R(n); return;
		case 0x6A: set_fpscr(R(n)); return;
		case 0xFA: s.dbr = R(n); return;
		case 0x0B: { u32 npr = s.pc + 2, npc = R(n); delay_slot(); s.pr = npr; s.pc = npc; return; }   // jsr
		case 0x1B: { u8 v = rd8(R(n)); T(v == 0); wr8(R(n), v | 0x80); return; }                    // tas.b
		case 0x2B: { u32 npc = R(n); delay_slot(); s.pc = npc; return; }                             // jmp
		case 0x0E:
			set_sr(R(n));
			if (sr_decode())
				take_interrupt();
			return;
		case 0x1E: s.gbr = R(n); return;
		case 0x2E: s.vbr = R(n); return;
		case 0x3E: s.ssr = R(n); return;
		case 0x4E: s.spc = R(n); return;
		}
		switch (op & 0x8F)
		{
		case 0x83: { u32 a = R(n) - 4; wr32(a, s.r_bank[(op >> 4) & 7]); R(n) = a; return; }
		case 0x87: s.r_bank[(op >> 4) & 7] = rd32(R(n)); R(n) += 4; return;
		case 0x8E: s.r_bank[(op >> 4) & 7] = R(n); return;
		}
		switch (op & 0xF)
		{
		case 0xC:                                                                   // shad
		{
			s32 sh = (s32)R(m);
			if (sh >= 0) R(n) <<= (sh & 31);
			else if ((sh & 31) == 0) R(n) = ((s32)R(n) < 0) ? 0xFFFFFFFF : 0;
			else R(n) = (u32)((s32)R(n) >> ((~sh & 31) + 1));
			return;
		}
		case 0xD:                                                                   // shld
		{
			s32 sh = (s32)R(m);
			if (sh >= 0) R(n) <<= (sh & 31);
			else if ((sh & 31) == 0) R(n) = 0;
			else R(n) >>= ((~sh & 31) + 1);
			return;
		}
		case 0xF:                                                                   // mac.w
		{
			// Reference: S=1 (saturation) stops the emulator; VF4 never sets it
			s32 rn = (s16)rd16(R(n));
			s32 rm = (s16)rd16(R(m) + (n == m ? 2 : 0));
			R(n) += 2;
			R(m) += 2;
			u64 mac = ((u64)s.mach << 32 | s.macl) + (u64)(s64)(rm * rn);
			s.mach = (u32)(mac >> 32);
			s.macl = (u32)mac;
			return;
		}
		}
		break;

	case 0x5: R(n) = rd32(R(m) + (op & 0xF) * 4); return;

	case 0x6:
		switch (op & 0xF)
		{
		case 0x0: R(n) = (s32)(s8)rd8(R(m)); return;
		case 0x1: R(n) = (s32)(s16)rd16(R(m)); return;
		case 0x2: R(n) = rd32(R(m)); return;
		case 0x3: R(n) = R(m); return;
		case 0x4: { u32 v = (s32)(s8)rd8(R(m)); if (n != m) R(m) += 1; R(n) = v; return; }
		case 0x5: { u32 v = (s32)(s16)rd16(R(m)); if (n != m) R(m) += 2; R(n) = v; return; }
		case 0x6: { u32 v = rd32(R(m)); if (n != m) R(m) += 4; R(n) = v; return; }
		case 0x7: R(n) = ~R(m); return;
		case 0x8: R(n) = (R(m) & 0xFFFF0000) | ((R(m) & 0xFF) << 8) | ((R(m) >> 8) & 0xFF); return;
		case 0x9: R(n) = (R(m) << 16) | (R(m) >> 16); return;
		case 0xA:
		{
			u32 tmp = 0 - R(m);
			R(n) = tmp - s.t;
			s.t = (0 < tmp) || (tmp < R(n)) ? 1 : 0;
			return;
		}
		case 0xB: R(n) = 0 - R(m); return;
		case 0xC: R(n) = R(m) & 0xFF; return;
		case 0xD: R(n) = R(m) & 0xFFFF; return;
		case 0xE: R(n) = (s32)(s8)R(m); return;
		case 0xF: R(n) = (s32)(s16)R(m); return;
		}
		break;

	case 0x7: R(n) += simm8(op); return;

	case 0x8:
		switch ((op >> 8) & 0xF)
		{
		case 0x0: wr8(R(m) + (op & 0xF), R(0)); return;
		case 0x1: wr16(R(m) + (op & 0xF) * 2, R(0)); return;
		case 0x4: R(0) = (s32)(s8)rd8(R(m) + (op & 0xF)); return;
		case 0x5: R(0) = (s32)(s16)rd16(R(m) + (op & 0xF) * 2); return;
		case 0x8: T(R(0) == (u32)simm8(op)); return;
		case 0x9: if (s.t) s.pc = s.pc + 2 + simm8(op) * 2; return;
		case 0xB: if (!s.t) s.pc = s.pc + 2 + simm8(op) * 2; return;
		case 0xD: if (s.t) { u32 npc = s.pc + 2 + simm8(op) * 2; delay_slot(); s.pc = npc; } return;
		case 0xF: if (!s.t) { u32 npc = s.pc + 2 + simm8(op) * 2; delay_slot(); s.pc = npc; } return;
		}
		break;

	case 0x9: R(n) = (s32)(s16)rd16(s.pc + 2 + (op & 0xFF) * 2); return;
	case 0xA: { u32 npc = s.pc + 2 + simm12(op) * 2; delay_slot(); s.pc = npc; return; }
	case 0xB: { u32 npr = s.pc + 2, npc = s.pc + 2 + simm12(op) * 2; delay_slot(); s.pr = npr; s.pc = npc; return; }

	case 0xC:
	{
		u32 d = op & 0xFF;
		switch ((op >> 8) & 0xF)
		{
		case 0x0: wr8(s.gbr + d, R(0)); return;
		case 0x1: wr16(s.gbr + d * 2, R(0)); return;
		case 0x2: wr32(s.gbr + d * 4, R(0)); return;
		case 0x3:                                                                   // trapa
			s.tra = d << 2;
			exception(s.pc, EX_TRAP);
			s.cycle_counter += 5;   // Reference: trapa is not a thrown exception, so no drain cost
			return;
		case 0x4: R(0) = (s32)(s8)rd8(s.gbr + d); return;
		case 0x5: R(0) = (s32)(s16)rd16(s.gbr + d * 2); return;
		case 0x6: R(0) = rd32(s.gbr + d * 4); return;
		case 0x7: R(0) = ((s.pc + 2) & ~3u) + d * 4; return;
		case 0x8: T((R(0) & d) == 0); return;
		case 0x9: R(0) &= d; return;
		case 0xA: R(0) ^= d; return;
		case 0xB: R(0) |= d; return;
		case 0xC: T((rd8(s.gbr + R(0)) & d) == 0); return;
		case 0xD: { u32 a = s.gbr + R(0); wr8(a, rd8(a) & d); return; }
		case 0xE: { u32 a = s.gbr + R(0); wr8(a, rd8(a) ^ d); return; }
		case 0xF: { u32 a = s.gbr + R(0); wr8(a, rd8(a) | d); return; }
		}
		break;
	}

	case 0xD: R(n) = rd32(((s.pc + 2) & ~3u) + (op & 0xFF) * 4); return;
	case 0xE: R(n) = (u32)simm8(op); return;
	case 0xF: op_fpu(op); return;
	}
	throw Raise{s.pc - 2, EX_ILLEGAL};
}

// ---------------------------------------------------------------------------------------------------------------
// The FPU

namespace {
inline double get_dr(const float *fr, u32 i)
{
	u64 v = (u64)fbits(fr[i * 2]) << 32 | fbits(fr[i * 2 + 1]);
	double d;
	memcpy(&d, &v, 8);
	return d;
}
inline void set_dr(float *fr, u32 i, double d)
{
	u64 v;
	memcpy(&v, &d, 8);
	fr[i * 2] = bitsf((u32)(v >> 32));
	fr[i * 2 + 1] = bitsf((u32)v);
}
// The 64-bit form the reference moves with fmov when SZ=1: fr[2n] is the low word (the word at the lower address)
inline u64 get_pair(const float *f, u32 i) { return (u64)fbits(f[i * 2 + 1]) << 32 | fbits(f[i * 2]); }
inline void set_pair(float *f, u32 i, u64 v) { f[i * 2] = bitsf((u32)v); f[i * 2 + 1] = bitsf((u32)(v >> 32)); }

// ARM64's default NaN (FPCR.DN, as the reference runs) on a host without it, x86-64's SSE: a NaN an arithmetic
// operation gives comes out as 0x7FC00000 (a double's 0x7FF8000000000000), not the input's or SSE's own 0xFFC00000.
// VF4 makes NaNs in play (two in its fight's work at field 1090 of the versus check) and keeps them in RAM, so both
// hosts must agree: online, and against the reference. Nothing on ARM64.
inline float dn(float f)
{
#if SH4_HOST_X64
	if (f != f) return bitsf(0x7FC00000);
#endif
	return f;
}
inline double dn(double d)
{
#if SH4_HOST_X64
	if (d != d) { const u64 q = 0x7FF8000000000000ull; memcpy(&d, &q, 8); }
#endif
	return d;
}

// float/double to int as the reference gets it on ARM64 (fcvtzs saturates; NaN handled before)
inline u32 to_int(double f)
{
	if (f >= 2147483648.0) return 0x7FFFFFFF;
	if (f <= -2147483649.0) return 0x80000000;
	return (u32)(s32)f;
}
} // namespace

void fpu_ftrc(State &s, u32 n)
{
	const float f = s.fr[n];
	if (std::isnan(f)) s.fpul = 0x80000000;
	else
	{
		s.fpul = to_int(f);
		// Reference: results above 0x7FFFFF80 become 0x7FFFFFFF
		if ((s32)s.fpul > 0x7FFFFF80) s.fpul = 0x7FFFFFFF;
	}
}

void fpu_fsqrt(State &s, u32 n) { s.fr[n] = dn(sqrtf(s.fr[n])); }

// Reference: exact 1/sqrt, not the SH-4's estimate
void fpu_fsrra(State &s, u32 n) { s.fr[n] = dn(1.f / sqrtf(s.fr[n])); }

void fpu_fsca(State &s, u32 n)
{
	u32 v = n & 0xE, i = s.fpul & 0xFFFF;
	s.fr[v] = fsca_sin(i);
	s.fr[v + 1] = fsca_sin((i + 0x4000) & 0xFFFF);
}

void fpu_fipr(State &s, u32 n)
{
	const float *fr = s.fr;
	u32 a = n & 0xC, c = (n & 3) << 2;
	double idp = (double)fr[a] * fr[c];
	idp += (double)fr[a + 1] * fr[c + 1];
	idp += (double)fr[a + 2] * fr[c + 2];
	idp += (double)fr[a + 3] * fr[c + 3];
	s.fr[a + 3] = dn((float)idp);
}

void fpu_ftrv(State &s, u32 n)
{
	const float *fr = s.fr, *xf = s.xf;
	u32 v = n & 0xC;
	double r[4];
	for (int i = 0; i < 4; i++)
		r[i] = (double)xf[i] * fr[v] + (double)xf[4 + i] * fr[v + 1] + (double)xf[8 + i] * fr[v + 2] +
		       (double)xf[12 + i] * fr[v + 3];
	for (int i = 0; i < 4; i++)
		s.fr[v + i] = dn((float)r[i]);
}

// Reference: fused. x86-64's own, not std::fma: that's the system's C library, and Windows', on a CPU with no FMA3
// (Intel's before 2013, and Pentiums and Celerons long after), leaves denormal inputs as they are though the mode set
// above flushes them. One bit off in the game's RAM, so that PC was out of step with every other from a match's first
// frame, watching or playing (issue 12; shown on a real Windows, 16 Dec: docs/HANDOVER.md). It was slow there too.
// So: the CPU's instruction where it has one, and the same bits worked out where it hasn't.
namespace {
#if SH4_HOST_X64
__attribute__((target("fma"))) float fused_cpu(float a, float b, float c)
{
	return _mm_cvtss_f32(_mm_fmadd_ss(_mm_set_ss(a), _mm_set_ss(b), _mm_set_ss(c)));
}
float fused_soft(float a, float b, float c) { return fused_by_hand(a, b, c); }
// (VF4_TEST_FUSED: "soft" the one worked out, whatever the CPU)
float (*const fused)(float, float, float) = [] {
	const char *t = getenv("VF4_TEST_FUSED");
	__builtin_cpu_init();
	return __builtin_cpu_supports("fma") && !(t && !strcmp(t, "soft")) ? fused_cpu : fused_soft;
}();
#elif defined(__aarch64__)
// (VF4_TEST_FUSED=windows: as Windows' library without FMA3 did it, the denormals not flushed going in: a check's canary)
const bool fused_windows = [] { const char *t = getenv("VF4_TEST_FUSED"); return t && !strcmp(t, "windows"); }();
__attribute__((noinline)) float fused_as_windows(float a, float b, float c)
{
	u64 was;
	asm volatile("mrs %0, fpcr" : "=r"(was));
	asm volatile("msr fpcr, %0" : : "r"(was & ~(1ull << 24)));
	float r;
	asm volatile("fmadd %s0, %s1, %s2, %s3" : "=w"(r) : "w"(a), "w"(b), "w"(c));
	asm volatile("msr fpcr, %0" : : "r"(was));
	u32 u;
	memcpy(&u, &r, 4);
	if ((was >> 24 & 1) && !(u & 0x7F800000)) u &= 0x80000000;   // (the result still flushed)
	return bitsf(u);
}
float fused(float a, float b, float c) { return fused_windows ? fused_as_windows(a, b, c) : std::fma(a, b, c); }
#else
float fused(float a, float b, float c) { return std::fma(a, b, c); }
#endif
} // namespace

void fpu_fmac(State &s, u32 n, u32 m) { s.fr[n] = dn(fused(s.fr[0], s.fr[m], s.fr[n])); }

void Cpu::op_fpu(u16 op)
{
	const u32 n = n_of(op), m = m_of(op);
	Bus &b = *bus;
	const bool pr = s.fpscr & FPSCR_PR, sz = s.fpscr & FPSCR_SZ;
	float *fr = s.fr, *xf = s.xf;
	auto u = [&](u32 i) -> u32 { return fbits(fr[i]); };
	auto setu = [&](u32 i, u32 v) { fr[i] = bitsf(v); };
	auto wr32 = [&](u32 a, u32 v) { b.write32(a, v); };
	auto wr64 = [&](u32 a, u64 v) { b.write64(a, v); };
	// SZ=1 register selectors: bit 0 of the register field picks XD
	auto pair_get = [&](u32 r) { return (r & 1) ? get_pair(xf, r >> 1) : get_pair(fr, r >> 1); };
	auto pair_set = [&](u32 r, u64 v) { if (r & 1) set_pair(xf, r >> 1, v); else set_pair(fr, r >> 1, v); };

	switch (op & 0xF)
	{
	case 0x0: if (!pr) fr[n] = dn(fr[n] + fr[m]); else set_dr(fr, n >> 1, dn(get_dr(fr, n >> 1) + get_dr(fr, m >> 1))); return;
	case 0x1: if (!pr) fr[n] = dn(fr[n] - fr[m]); else set_dr(fr, n >> 1, dn(get_dr(fr, n >> 1) - get_dr(fr, m >> 1))); return;
	case 0x2: if (!pr) fr[n] = dn(fr[n] * fr[m]); else set_dr(fr, n >> 1, dn(get_dr(fr, n >> 1) * get_dr(fr, m >> 1))); return;
	case 0x3: if (!pr) fr[n] = dn(fr[n] / fr[m]); else set_dr(fr, n >> 1, dn(get_dr(fr, n >> 1) / get_dr(fr, m >> 1))); return;
	case 0x4: s.t = (!pr ? fr[m] == fr[n] : get_dr(fr, n >> 1) == get_dr(fr, m >> 1)) ? 1 : 0; return;
	case 0x5: s.t = (!pr ? fr[n] > fr[m] : get_dr(fr, n >> 1) > get_dr(fr, m >> 1)) ? 1 : 0; return;
	case 0x6:
		if (!sz) setu(n, b.read32(R(m) + R(0)));
		else pair_set(n, b.read64(R(m) + R(0)));
		return;
	case 0x7:
		if (!sz) wr32(R(0) + R(n), u(m));
		else wr64(R(n) + R(0), pair_get(m));
		return;
	case 0x8:
		if (!sz) setu(n, b.read32(R(m)));
		else pair_set(n, b.read64(R(m)));
		return;
	case 0x9:
		if (!sz) { setu(n, b.read32(R(m))); R(m) += 4; }
		else { pair_set(n, b.read64(R(m))); R(m) += 8; }
		return;
	case 0xA:
		if (!sz) wr32(R(n), u(m));
		else wr64(R(n), pair_get(m));
		return;
	case 0xB:
		if (!sz) { u32 a = R(n) - 4; wr32(a, u(m)); R(n) = a; }
		else { u32 a = R(n) - 8; wr64(a, pair_get(m)); R(n) = a; }
		return;
	case 0xC:
		if (!sz) fr[n] = fr[m];
		else pair_set(n, pair_get(m));
		return;
	case 0xE:
		// Reference: fused (std::fma); PR=1 does nothing
		if (!pr) fpu_fmac(s, n, m);
		return;
	case 0xD:
		switch ((op >> 4) & 0xF)
		{
		case 0x0: setu(n, s.fpul); return;                                             // fsts
		case 0x1: s.fpul = u(n); return;                                               // flds
		case 0x2:                                                                      // float
			if (!pr) fr[n] = (float)(s32)s.fpul;
			else set_dr(fr, n >> 1, (double)(s32)s.fpul);
			return;
		case 0x3:                                                                      // ftrc
			if (!pr)
				fpu_ftrc(s, n);
			else
			{
				double f = get_dr(fr, n >> 1);
				s.fpul = std::isnan(f) ? 0x80000000 : to_int(f);
			}
			return;
		case 0x4: setu(n, u(n) ^ 0x80000000); return;                                  // fneg (Reference: PR=1 too)
		case 0x5: if (!pr) setu(n, u(n) & 0x7FFFFFFF); else setu(n & 0xE, u(n & 0xE) & 0x7FFFFFFF); return;
		case 0x6:                                                                      // fsqrt
			if (!pr) fpu_fsqrt(s, n);
			else set_dr(fr, n >> 1, dn(sqrt(get_dr(fr, n >> 1))));
			return;
		case 0x7:                                                                      // fsrra
			// Reference: exact 1/sqrt, not the SH-4's estimate; PR=1 does nothing. VF4 never runs it (step 0).
			if (!pr) fpu_fsrra(s, n);
			return;
		case 0x8: if (!pr) fr[n] = 0.0f; return;
		case 0x9: if (!pr) fr[n] = 1.0f; return;
		case 0xA:                                                                      // fcnvsd
			if (pr) set_dr(fr, n >> 1, (double)bitsf(s.fpul));
			return;
		case 0xB:                                                                      // fcnvds
			if (pr) s.fpul = fbits((float)get_dr(fr, n >> 1));
			return;
		case 0xE:                                                                      // fipr
			if (!pr)
				fpu_fipr(s, n);
			return;
		case 0xF:
			if (op == 0xFBFD) { set_fpscr(s.fpscr ^ FPSCR_FR); return; }                // frchg
			if (op == 0xF3FD) { s.fpscr ^= FPSCR_SZ; return; }                          // fschg
			if ((op & 0x0300) == 0x0100)                                                // ftrv
			{
				if (!pr) fpu_ftrv(s, n);
				return;
			}
			if ((op & 0x0100) == 0)                                                     // fsca
			{
				// Sine and cosine of FPUL/65536 turns into FRn, FRn+1. The real SH-4 gives approximations; the
				// reference uses a table of its results, which is not ours to ship, so by default these are
				// computed sines (54% bit-identical, the rest within ~2,000 ulps). load_fsca_table() swaps in the
				// hardware table where a copy exists on the machine (for the lockstep checks).
				// Reference: in double-precision mode (PR=1) it does nothing.
				if (!pr) fpu_fsca(s, n);
				return;
			}
			break;
		}
		break;
	}
	throw Raise{s.pc - 2, EX_ILLEGAL};
}

// ---------------------------------------------------------------------------------------------------------------
// fsca's table: sin(i * 2pi / 65536) for i < 32768; the second half is the first negated (as on the SH-4)

namespace {
// (made with +, -, * and / alone, not the platform's std::sin: Windows' sin is the UCRT's, Microsoft's own, and a
// value rounded the other way there would have put a Windows player's game out of step with a Mac's or Linux's online.
// Contraction is off for src/sh4 (the Makefile's SH4_FLAGS), so this is the same on every machine; checked equal, all
// 32,768 values, to macOS's and glibc's (x86-64 and ARM64) tables as they were: an independent performance audit, 18 Dec)
double own_sin(int i)   // sin(i * pi / 32768), 0 <= i <= 32768
{
	if (i > 16384) i = 32768 - i;                    // sin(pi - x) = sin(x)
	const bool by_cos = i > 8192;                    // past pi/4: cos(pi/2 - x)
	const int k = by_cos ? 16384 - i : i;            // x = k pi / 32768, at most pi/4
	const double x = k * (3.14159265358979323846 / 32768.0), x2 = x * x;
	double term = by_cos ? 1.0 : x, sum = term;
	for (int n = by_cos ? 1 : 2; n < 40; n++)        // the Taylor series till its terms are nothing
	{
		const double d = by_cos ? double(2 * n - 1) * double(2 * n) : double(2 * n - 2) * double(2 * n - 1);
		term = -term * x2 / d;
		sum += term;
		if (std::fabs(term) < 1e-40) break;
	}
	return sum;
}
float sin_half[0x8000];
struct FscaInit
{
	FscaInit()
	{
		for (int i = 0; i < 0x8000; i++)
			sin_half[i] = (float)own_sin(i);
	}
} fsca_init;
} // namespace

float fsca_sin(u32 i)
{
	return i < 0x8000 ? sin_half[i] : -sin_half[i - 0x8000];
}

bool load_fsca_table(const char *path)
{
	FILE *f = fopen(path, "rb");
	if (!f)
		return false;
	float t[0x8000];
	bool ok = fread(t, 4, 0x8000, f) == 0x8000;
	fclose(f);
	if (ok)
		memcpy(sin_half, t, sizeof t);
	return ok;
}

} // namespace sh4
