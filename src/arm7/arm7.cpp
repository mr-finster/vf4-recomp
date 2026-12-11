// The ARM7 interpreter. Written from the ARM architecture manual (ARMv4, ARM state); where the reference does
// something else, the code follows the reference and says "Reference:". tools/armcheck holds it to the reference
// instruction by instruction.
#include "arm7.h"

#include <array>
#include <cstring>
#include <utility>

namespace arm7 {

namespace {

u32 ror(u32 v, u32 n) { n &= 31; return n ? (v >> n) | (v << (32 - n)) : v; }

// Per condition code, a bit per value of the flags nibble (N, Z, C, V in bits 3-0): set when the condition holds
constexpr u16 cond_mask(u32 cond)
{
	u16 m = 0;
	for (u32 f = 0; f < 16; f++)
	{
		bool n = f & 8, z = f & 4, c = f & 2, v = f & 1, ok = false;
		switch (cond)
		{
		case 0x0: ok = z; break;
		case 0x1: ok = !z; break;
		case 0x2: ok = c; break;
		case 0x3: ok = !c; break;
		case 0x4: ok = n; break;
		case 0x5: ok = !n; break;
		case 0x6: ok = v; break;
		case 0x7: ok = !v; break;
		case 0x8: ok = c && !z; break;
		case 0x9: ok = !c || z; break;
		case 0xA: ok = n == v; break;
		case 0xB: ok = n != v; break;
		case 0xC: ok = !z && n == v; break;
		case 0xD: ok = z || n != v; break;
		case 0xE: ok = true; break;
		default: ok = false; break;                 // 0xF: never
		}
		if (ok)
			m |= (u16)(1u << f);
	}
	return m;
}

constexpr u16 cond_table[16] = {
	cond_mask(0x0), cond_mask(0x1), cond_mask(0x2), cond_mask(0x3), cond_mask(0x4), cond_mask(0x5),
	cond_mask(0x6), cond_mask(0x7), cond_mask(0x8), cond_mask(0x9), cond_mask(0xA), cond_mask(0xB),
	cond_mask(0xC), cond_mask(0xD), cond_mask(0xE), cond_mask(0xF),
};
int popcount16(u32 v) { return __builtin_popcount(v & 0xFFFF); }

// Multiply timing: one cycle per 8 bits of the multiplier that are not all sign (or, unsigned, all zero)
int mul_cycles(u32 rs, bool sign_terminate)
{
	if (sign_terminate && (s32)rs < 0)
		rs = ~rs;
	if ((rs & 0xFFFFFF00) == 0) return 1;
	if ((rs & 0xFFFF0000) == 0) return 2;
	if ((rs & 0xFF000000) == 0) return 3;
	return 4;
}

} // namespace

// ---------------------------------------------------------------------------------------------------------------
// Modes and the PSRs

// Reference: the F bit of the stored CPSR is never cleared here, only set
void Cpu::update_cpsr()
{
	u32 v = r[R_CPSR] & 0x40;
	v |= r[R_FLAGS] & 0xF0000000;
	if (!fiq_enable) v |= 0x40;
	if (!irq_enable) v |= 0x80;
	v |= (u32)mode & 0x1F;
	r[R_CPSR] = v;
}

void Cpu::update_flags()
{
	u32 v = r[R_CPSR];
	r[R_FLAGS] = (r[R_FLAGS] & 0x0FFFFFFF) | (v & 0xF0000000);
	irq_enable = !(v & 0x80);
	fiq_enable = !(v & 0x40);
	update_intc();
}

// Banks the current mode's registers out and the new mode's in. Reference: leaving user or system mode copies the
// CPSR into the SPSR word; entering a mode other than FIQ sets the CPSR word from the SPSR word; an unknown mode
// stops the CPU.
void Cpu::switch_mode(int m, bool save)
{
	update_cpsr();
	switch (mode)
	{
	case 0x10: case 0x1F:
		r[R13_USR] = r[13]; r[R14_USR] = r[14];
		r[R_SPSR] = r[R_CPSR];
		break;
	case 0x11:
		for (int i = 0; i < 5; i++) std::swap(r[R8_FIQ + i], r[8 + i]);
		r[R13_FIQ] = r[13]; r[R14_FIQ] = r[14]; r[SPSR_FIQ] = r[R_SPSR];
		break;
	case 0x12: r[R13_IRQ] = r[13]; r[R14_IRQ] = r[14]; r[SPSR_IRQ] = r[R_SPSR]; break;
	case 0x13: r[R13_SVC] = r[13]; r[R14_SVC] = r[14]; r[SPSR_SVC] = r[R_SPSR]; break;
	case 0x17: r[R13_ABT] = r[13]; r[R14_ABT] = r[14]; r[SPSR_ABT] = r[R_SPSR]; break;
	case 0x1B: r[R13_UND] = r[13]; r[R14_UND] = r[14]; r[SPSR_UND] = r[R_SPSR]; break;
	}
	u32 cpsr = r[R_CPSR], spsr = r[R_SPSR];
	auto enter = [&](int r13, int r14, int saved) {
		r[13] = r[r13]; r[14] = r[r14];
		r[R_CPSR] = spsr;
		r[R_SPSR] = save ? cpsr : r[saved];
	};
	switch (m)
	{
	case 0x10: case 0x1F:
		r[13] = r[R13_USR]; r[14] = r[R14_USR];
		r[R_CPSR] = spsr;
		break;
	case 0x11:
		for (int i = 0; i < 5; i++) std::swap(r[8 + i], r[R8_FIQ + i]);
		r[13] = r[R13_FIQ]; r[14] = r[R14_FIQ];
		r[R_SPSR] = save ? cpsr : r[SPSR_FIQ];
		break;
	case 0x12: enter(R13_IRQ, R14_IRQ, SPSR_IRQ); break;
	case 0x13: enter(R13_SVC, R14_SVC, SPSR_SVC); break;
	case 0x17: enter(R13_ABT, R14_ABT, SPSR_ABT); break;
	case 0x1B: enter(R13_UND, R14_UND, SPSR_UND); break;
	default:
		enabled = false;
		break;
	}
	mode = m;
	update_flags();
	update_cpsr();
}

void Cpu::reset()
{
	for (u32 &x : r) x = 0;
	fiq_line = false;
	enabled = false;
	mode = 0x13;
	r[13] = 0x03007F00;
	r[R13_IRQ] = 0x03007FA0;
	r[R13_SVC] = 0x03007FE0;
	irq_enable = true;
	fiq_enable = false;
	update_intc();
	r[R_CPSR] |= 0x40;
	update_cpsr();
	r[R_NEXT_PC] = 0;
	r[R_PC] = 4;
}

void Cpu::set_enabled(bool on)
{
	if (!enabled && on)
		reset();
	enabled = on;
}

// Reference: the return address saved for FIQ is the next instruction plus 4 (so "subs pc, lr, #4" returns to it)
void Cpu::fiq()
{
	u32 ret = r[R_NEXT_PC] + 4;
	switch_mode(0x11, true);
	r[14] = ret;
	irq_enable = false;
	fiq_enable = false;
	update_intc();
	r[R_NEXT_PC] = 0x1C;
}

// Reference: the return address saved for SWI and undefined instructions is the address after the instruction
// plus 4, and the stored CPSR word is not updated with the I bit
void Cpu::swi()
{
	u32 ret = r[R_NEXT_PC] + 4;
	switch_mode(0x13, true);
	r[14] = ret;
	irq_enable = false;
	r[R_NEXT_PC] = 0x08;
}

void Cpu::undefined()
{
	u32 ret = r[R_NEXT_PC] + 4;
	switch_mode(0x1B, true);
	r[14] = ret;
	irq_enable = false;
	r[R_NEXT_PC] = 0x04;
}

void Cpu::branch_to(u32 target)
{
	r[R_PC] = target;
	r[R_NEXT_PC] = target;
	r[R_PC] += 4;
}

// ---------------------------------------------------------------------------------------------------------------
// Data accesses

inline u8 Cpu::load8(u32 addr)
{
	u32 a = addr & bus->ram_addr_mask;
	if (bus->ram && a < bus->ram_size)
		return bus->ram[a];
	return bus->read8(addr);
}

inline u16 Cpu::load16(u32 addr)
{
	u32 a = addr & bus->ram_addr_mask;
	if (bus->ram && a < bus->ram_size)
	{
		u16 v;
		memcpy(&v, bus->ram + (a & ~1u), 2);
		return v;
	}
	return bus->read16(addr);
}

inline u32 Cpu::load32(u32 addr)
{
	u32 a = addr & bus->ram_addr_mask;
	if (bus->ram && a < bus->ram_size)
	{
		u32 v;
		memcpy(&v, bus->ram + (a & ~3u), 4);
		return ror(v, (a & 3) * 8);                  // an unaligned word load rotates
	}
	return bus->read32(addr);
}

inline void Cpu::store8(u32 addr, u8 v)
{
	u32 a = addr & bus->ram_addr_mask;
	if (bus->ram && a < bus->ram_size)
	{
		bus->ram[a] = v;
		if (bus->ram_gen) bus->ram_gen[a >> 12] = *bus->ram_gen_now;
	}
	else
		bus->write8(addr, v);
}

inline void Cpu::store32(u32 addr, u32 v)
{
	u32 a = addr & bus->ram_addr_mask;
	if (bus->ram && a < bus->ram_size)
	{
		memcpy(bus->ram + (a & ~3u), &v, 4);
		if (bus->ram_gen) bus->ram_gen[a >> 12] = *bus->ram_gen_now;
	}
	else
		bus->write32(addr, v);
}

// ---------------------------------------------------------------------------------------------------------------
// The loop

inline void Cpu::step_inline()
{
	if (r[R_FIQ_PENDING])
		fiq();
	u32 pc = r[R_NEXT_PC];
	r[R_PC] = pc + 8;
	u32 op;
	if (const u8 *code = bus->code)
		memcpy(&op, code + (pc & bus->code_mask), 4);
	else
		op = bus->fetch32(pc);
	if (on_exec)
		on_exec(pc, op);
	r[R_NEXT_PC] = pc + 4;
	execute_inline(op);
}

void Cpu::step()
{
	step_inline();
}

void Cpu::run(int cycles)
{
	if (!enabled)
		return;
	ticks -= cycles;
	const u8 *const code = bus->code;
	if (!code || on_exec)
	{
		while (ticks < 0)
			step_inline();
		return;
	}
	if (jit_on)
	{
		run_jit();
		return;
	}
	// step_inline() with what cannot change inside the loop (the code pointer, no trace) taken out of it
	const u32 code_mask = bus->code_mask;
	while (ticks < 0)
	{
		if (r[R_FIQ_PENDING])
			fiq();
		u32 pc = r[R_NEXT_PC];
		r[R_PC] = pc + 8;
		u32 op;
		memcpy(&op, code + (pc & code_mask), 4);
		r[R_NEXT_PC] = pc + 4;
		execute_inline(op);
	}
}

bool Cpu::condition(u32 op) const
{
	return (cond_table[op >> 28] >> (r[R_FLAGS] >> 28)) & 1;
}

// The handlers, one per value of bits 20-27 and 4-7 of the instruction (what the decoding depends on), so that an
// instruction costs one call through the table rather than a chain of tests; the data processing and single
// transfer handlers are those functions specialised on their decoded fields.
struct Exec
{
	using Handler = void (*)(Cpu &, u32);

	static void undefined(Cpu &c, u32) { c.undefined(); }
	static void multiply(Cpu &c, u32 op) { c.multiply(op); }
	static void halfword(Cpu &c, u32 op) { c.halfword(op); }   // LDRSB, LDRSH
	static void block_transfer(Cpu &c, u32 op) { c.block_transfer(op); }
	template <bool WORD> static void swap(Cpu &c, u32 op)
	{
		// SWP, SWPB
		u32 addr = c.r[(op >> 16) & 15];
		int rd = (op >> 12) & 15;
		if (WORD)
		{
			u32 t = c.load32(addr);
			c.store32(addr, c.r[op & 15]);
			c.r[rd] = t;
		}
		else
		{
			u32 t = c.load8(addr);
			c.store8(addr, (u8)c.r[op & 15]);
			c.r[rd] = t;
		}
	}
	static void mrs_cpsr(Cpu &c, u32 op)
	{
		c.update_cpsr();
		c.r[(op >> 12) & 15] = c.r[R_CPSR];
	}
	static void mrs_spsr(Cpu &c, u32 op) { c.r[(op >> 12) & 15] = c.r[R_SPSR]; }
	template <bool SPSR> static void msr_reg(Cpu &c, u32 op) { c.msr(op, c.r[op & 15], SPSR); }
	template <bool SPSR> static void msr_imm(Cpu &c, u32 op) { c.msr(op, ror(op & 0xFF, (op >> 7) & 0x1E), SPSR); }
	template <u32 OPC, bool S, u32 FORM> static void dp(Cpu &c, u32 op) { c.data_processing(op, OPC, S, FORM); }
	template <bool P, bool U, bool B, bool W, bool L, u32 FORM> static void st(Cpu &c, u32 op)
	{
		c.single_transfer(op, P, U, B, W, L, FORM);
	}
	template <bool LINK> static void branch(Cpu &c, u32 op)
	{
		// B, BL
		c.ticks += 3;
		u32 offset = (u32)((s32)(op << 8) >> 6);
		if (LINK)
			c.r[14] = c.r[R_PC] - 4;
		c.branch_to(c.r[R_PC] + offset);
	}
	static void swi(Cpu &c, u32)
	{
		c.ticks += 3;
		c.swi();
	}

	// The handler for bits 20-27 (HI) and 4-7 (LO)
	template <u32 I> static constexpr Handler pick()
	{
		constexpr u32 hi = I >> 4, lo = I & 15;
		switch (hi >> 5)                         // bits 25-27
		{
		case 0:
			if (lo == 9)
			{
				if (hi < 0x10 && (hi < 0x04 || hi >= 0x08)) return &multiply;
				if (hi == 0x10) return &swap<true>;
				if (hi == 0x14) return &swap<false>;
				return &undefined;
			}
			if (lo == 0xB) return &undefined;    // Reference: LDRH and STRH are not implemented
			if (lo == 0xD || lo == 0xF) return (hi & 1) ? &halfword : &undefined;
			if ((hi & 0x19) == 0x10)             // TST, TEQ, CMP, CMN without S: the PSR transfers
			{
				if (lo != 0) return &undefined;
				if (hi == 0x10) return &mrs_cpsr;
				if (hi == 0x14) return &mrs_spsr;
				return hi == 0x16 ? &msr_reg<true> : &msr_reg<false>;
			}
			return &dp<(hi >> 1) & 15, hi & 1, (lo & 1) ? 5 + ((lo >> 1) & 3) : 1 + ((lo >> 1) & 3)>;
		case 1:
			if (hi == 0x30 || hi == 0x34) return &undefined;
			if (hi == 0x32) return &msr_imm<false>;
			if (hi == 0x36) return &msr_imm<true>;
			return &dp<(hi >> 1) & 15, hi & 1, 0>;
		case 2:
			return &st<(hi & 0x10) != 0, (hi & 8) != 0, (hi & 4) != 0, (hi & 2) != 0, (hi & 1) != 0, 0>;
		case 3:
			if (lo & 1) return &undefined;
			return &st<(hi & 0x10) != 0, (hi & 8) != 0, (hi & 4) != 0, (hi & 2) != 0, (hi & 1) != 0,
			           1 + ((lo >> 1) & 3)>;
		case 4:
			return &block_transfer;
		case 5:
			return (hi & 0x10) ? &branch<true> : &branch<false>;
		case 6:
			return &undefined;                   // coprocessor transfers
		default:
			return (hi & 0x10) ? &swi : &undefined;
		}
	}
	template <size_t... I> static constexpr std::array<Handler, 4096> make(std::index_sequence<I...>)
	{
		return {{pick<I>()...}};
	}
};

constexpr std::array<Exec::Handler, 4096> exec_table = Exec::make(std::make_index_sequence<4096>());

Cpu::Handler Cpu::handler(u32 op)
{
	return exec_table[((op >> 16) & 0xFF0) | ((op >> 4) & 0xF)];
}

inline void Cpu::execute_inline(u32 op)
{
	ticks += 6;
	if (!condition(op))
		return;
	exec_table[((op >> 16) & 0xFF0) | ((op >> 4) & 0xF)](*this, op);
}

void Cpu::execute(u32 op)
{
	execute_inline(op);
}

// ---------------------------------------------------------------------------------------------------------------
// Data processing

// opc, s and form are what bits 21-24, 20, 25, 4 and 5-6 say: each handler passes them as constants
[[gnu::always_inline]] inline void Cpu::data_processing(u32 op, u32 opc, bool s, u32 form)
{
	int rn = (op >> 16) & 15, rd = (op >> 12) & 15, rm = op & 15;
	bool c_out = C();
	u32 value;
	if (form == 0)
	{
		u32 shift = (op >> 7) & 0x1E;
		value = op & 0xFF;
		if (shift)
		{
			c_out = (value >> (shift - 1)) & 1;
			value = ror(value, shift);
		}
	}
	else if (form <= 4)
	{
		u32 shift = (op >> 7) & 31, v = r[rm];
		switch (form - 1)
		{
		case 0:
			if (shift) { c_out = (v >> (32 - shift)) & 1; value = v << shift; }
			else value = v;
			break;
		case 1:
			if (shift) { c_out = (v >> (shift - 1)) & 1; value = v >> shift; }
			else { c_out = v >> 31; value = 0; }
			break;
		case 2:
			if (shift) { c_out = ((s32)v >> (shift - 1)) & 1; value = (u32)((s32)v >> shift); }
			else { c_out = v >> 31; value = (v >> 31) ? 0xFFFFFFFF : 0; }
			break;
		default:
			if (shift) { c_out = (v >> (shift - 1)) & 1; value = ror(v, shift); }
			else { c_out = v & 1; value = (v >> 1) | ((u32)C() << 31); }
			break;
		}
	}
	else
	{
		ticks++;
		u32 shift = r[(op >> 8) & 15] & 0xFF;
		r[R_PC] += 4;                       // a shift by register reads the PC 12 bytes ahead
		u32 v = r[rm];
		switch (form - 5)
		{
		case 0:
			if (shift == 0) value = v;
			else if (shift < 32) { c_out = (v >> (32 - shift)) & 1; value = v << shift; }
			else if (shift == 32) { c_out = v & 1; value = 0; }
			else { c_out = false; value = 0; }
			break;
		case 1:
			if (shift == 0) value = v;
			else if (shift < 32) { c_out = (v >> (shift - 1)) & 1; value = v >> shift; }
			else if (shift == 32) { c_out = v >> 31; value = 0; }
			else { c_out = false; value = 0; }
			break;
		case 2:
			if (shift == 0) value = v;
			else if (shift < 32) { c_out = ((s32)v >> (shift - 1)) & 1; value = (u32)((s32)v >> shift); }
			else { c_out = v >> 31; value = (v >> 31) ? 0xFFFFFFFF : 0; }
			break;
		default:
			// Reference: a rotate by 0 (or a multiple of 32) gives the carry from bit 31
			if (shift & 31) { shift &= 31; c_out = (v >> (shift - 1)) & 1; value = ror(v, shift); }
			else { value = v; c_out = v >> 31; }
			break;
		}
	}

	u32 a = r[rn], res = 0;
	bool write = true, logical = false, carry = false, overflow = false;
	auto add = [&](u32 x, u32 y, u32 cin) {
		u64 t = (u64)x + y + cin;
		res = (u32)t;
		carry = ((x >> 31) & (y >> 31)) | ((x >> 31) & ~(res >> 31)) | ((y >> 31) & ~(res >> 31));
		overflow = (~(x ^ y) & (x ^ res)) >> 31;
	};
	auto sub = [&](u32 x, u32 y, u32 borrow) {
		res = x - y - borrow;
		carry = ((x >> 31) & ~(y >> 31)) | ((x >> 31) & ~(res >> 31)) | (~(y >> 31) & ~(res >> 31) & 1);
		overflow = ((x ^ y) & (x ^ res)) >> 31;
	};
	switch (opc)
	{
	case 0x0: res = a & value; logical = true; break;              // AND
	case 0x1: res = a ^ value; logical = true; break;              // EOR
	case 0x2: sub(a, value, 0); break;                             // SUB
	case 0x3: sub(value, a, 0); break;                             // RSB
	case 0x4: add(a, value, 0); break;                             // ADD
	case 0x5: add(a, value, C()); break;                           // ADC
	case 0x6: sub(a, value, !C()); break;                          // SBC
	case 0x7: sub(value, a, !C()); break;                          // RSC
	case 0x8: res = a & value; logical = true; write = false; break;   // TST
	case 0x9: res = a ^ value; logical = true; write = false; break;   // TEQ
	case 0xA: sub(a, value, 0); write = false; break;              // CMP
	case 0xB: add(a, value, 0); write = false; break;              // CMN
	case 0xC: res = a | value; logical = true; break;              // ORR
	case 0xD: res = value; logical = true; break;                  // MOV
	case 0xE: res = a & ~value; logical = true; break;             // BIC
	case 0xF: res = ~value; logical = true; break;                 // MVN
	}
	auto set_flags = [&] {
		// N, Z, C, and V unless logical, in one write
		u32 fl = r[R_FLAGS] & (logical ? 0x1FFFFFFFu : 0x0FFFFFFFu);
		fl |= (res & 0x80000000u) | (u32)(res == 0) << 30 | (u32)(logical ? c_out : carry) << 29;
		if (!logical)
			fl |= (u32)overflow << 28;
		r[R_FLAGS] = fl;
	};
	if (rd == 15)
	{
		// Reference: with Rd = PC the result goes to the PC without touching the flags, except that the tests
		// (TST, TEQ, CMP, CMN) still set them; S then copies the SPSR into the CPSR
		if (write)
			r[15] = res;
		else
			set_flags();
		if (s)
		{
			ticks++;
			switch_mode(r[R_SPSR] & 0x1F, false);
		}
		branch_to(r[15] & ~3u);
		return;
	}
	if (write)
		r[rd] = res;
	if (s)
		set_flags();
}

void Cpu::msr(u32 op, u32 value, bool spsr)
{
	if (spsr)
	{
		if (mode > 0x10 && mode < 0x1F)
		{
			u32 &p = r[R_SPSR];
			if (op & (1 << 16)) p = (p & 0xFFFFFF00) | (value & 0x000000FF);
			if (op & (1 << 17)) p = (p & 0xFFFF00FF) | (value & 0x0000FF00);
			if (op & (1 << 18)) p = (p & 0xFF00FFFF) | (value & 0x00FF0000);
			if (op & (1 << 19)) p = (p & 0x00FFFFFF) | (value & 0xFF000000);
		}
		return;
	}
	update_cpsr();
	u32 p = r[R_CPSR];
	if (mode > 0x10)
	{
		if (op & (1 << 16)) p = (p & 0xFFFFFF00) | (value & 0x000000FF);
		if (op & (1 << 17)) p = (p & 0xFFFF00FF) | (value & 0x0000FF00);
		if (op & (1 << 18)) p = (p & 0xFF00FFFF) | (value & 0x00FF0000);
	}
	if (op & (1 << 19)) p = (p & 0x00FFFFFF) | (value & 0xFF000000);
	p |= 0x10;
	switch_mode(p & 0x1F, false);
	r[R_CPSR] = p;
	update_flags();
}

// ---------------------------------------------------------------------------------------------------------------
// Multiplies

void Cpu::multiply(u32 op)
{
	u32 hi = (op >> 20) & 0xFF;
	bool s = hi & 1;
	u32 rm = r[op & 15], rs = r[(op >> 8) & 15];
	int rd = (op >> 16) & 15, rn = (op >> 12) & 15;
	switch (hi >> 1)
	{
	case 0:   // MUL
	case 1:   // MLA
	{
		bool acc = hi >> 1;
		u32 res = rm * rs + (acc ? r[rn] : 0);
		r[rd] = res;
		if (s) { setN(res >> 31); setZ(res == 0); }
		ticks += 1 + acc + mul_cycles(rs, true);
		return;
	}
	default:  // UMULL, UMLAL, SMULL, SMLAL: RdHi in bits 16-19, RdLo in 12-15
	{
		bool sign = (hi >> 2) & 1, acc = (hi >> 1) & 1;
		u64 res = sign ? (u64)((s64)(s32)rm * (s64)(s32)rs) : (u64)rm * rs;
		if (acc)
			res += ((u64)r[rd] << 32) | r[rn];
		r[rn] = (u32)res;
		r[rd] = (u32)(res >> 32);
		if (s) { setZ(res == 0); setN(r[rd] >> 31); }
		ticks += 1 + acc + mul_cycles(rs, sign);
		return;
	}
	}
}

// ---------------------------------------------------------------------------------------------------------------
// Loads and stores

// LDRSB and LDRSH (bits 7 and 4 set, 6-5 = 10 or 11, L set)
void Cpu::halfword(u32 op)
{
	bool pre = op & (1 << 24), up = op & (1 << 23), imm = op & (1 << 22), wb = op & (1 << 21);
	int rn = (op >> 16) & 15, rd = (op >> 12) & 15;
	u32 offset = imm ? ((op & 0xF) | ((op >> 4) & 0xF0)) : r[op & 15];
	u32 base = r[rn];
	u32 addr = pre ? (up ? base + offset : base - offset) : base;
	ticks += 4;
	u32 v = (op & 0x20) ? (u32)(s32)(int16_t)load16(addr) : (u32)(s32)(int8_t)load8(addr);
	r[rd] = v;
	if (rd != rn)
	{
		if (!pre)
			r[rn] = up ? addr + offset : addr - offset;
		else if (wb)
			r[rn] = addr;
	}
}

// LDR, STR, LDRB, STRB with an immediate or a shifted-register offset
// pre, up, byte, wb, load and form are what bits 24-20, 25 and 5-6 say: each handler passes them as constants
[[gnu::always_inline]] inline void Cpu::single_transfer(u32 op, bool pre, bool up, bool byte, bool wb, bool load,
                                                        u32 form)
{
	const bool reg_offset = form != 0;
	int rn = (op >> 16) & 15, rd = (op >> 12) & 15;
	u32 offset;
	if (!reg_offset)
		offset = op & 0xFFF;
	else
	{
		u32 shift = (op >> 7) & 31, v = r[op & 15];
		switch (form - 1)
		{
		case 0: offset = v << shift; break;
		case 1: offset = shift ? v >> shift : 0; break;   // Reference: LSR #0 gives 0 here
		case 2: offset = shift ? (u32)((s32)v >> shift) : ((v >> 31) ? 0xFFFFFFFF : 0); break;
		default: offset = shift ? ror(v, shift) : ((v >> 1) | ((u32)C() << 31)); break;
		}
	}
	u32 base = r[rn];
	u32 moved = up ? base + offset : base - offset;
	u32 addr = pre ? moved : base;
	if (!load)
	{
		if (pre && wb)
			r[rn] = addr;                    // Reference: written back before the store
		if (byte)
			store8(addr, (u8)r[rd]);
		else
			store32(addr, r[rd]);
		if (!pre)
			r[rn] = moved;
		ticks += 3;
		return;
	}
	r[rd] = byte ? load8(addr) : load32(addr);
	if (rd != rn && (!pre || wb))
		r[rn] = moved;
	ticks += 4;
	// Reference: a word load to the PC branches, except LDRT (post-indexed, W set) with an immediate offset
	if (rd == 15 && !byte && !(!reg_offset && !pre && wb))
	{
		ticks += 2;
		branch_to(r[15] & ~3u);
	}
}

// LDM, STM
void Cpu::block_transfer(u32 op)
{
	bool pre = op & (1 << 24), up = op & (1 << 23), user = op & (1 << 22), wb = op & (1 << 21);
	bool load = op & (1 << 20);
	int rn = (op >> 16) & 15;
	u32 n = popcount16(op);
	u32 base = r[rn];
	u32 addr, temp;
	if (up)
	{
		temp = base + 4 * n;
		addr = (pre ? base + 4 : base) & ~3u;
	}
	else
	{
		temp = base - 4 * n;
		addr = (pre ? temp : temp + 4) & ~3u;
	}
	ticks += 2;
	bool first = true;
	bool fiq_bank = user && mode == 0x11, usr_bank = user && mode != 0x10 && mode != 0x1F;
	auto slot = [&](int i) {
		if (user && !(load && (op & 0x8000)))
		{
			if (i >= 8 && i <= 12 && fiq_bank) return R8_FIQ + (i - 8);
			if (i >= 13 && i <= 14 && usr_bank) return i == 13 ? (int)R13_USR : (int)R14_USR;
		}
		return i;
	};
	if (!load)
	{
		for (u32 m = op & 0x7FFF; m; m &= m - 1)     // the registers listed, lowest first
		{
			int i = __builtin_ctz(m);
			store32(addr, r[slot(i)]);
			if (first && wb)
				r[rn] = temp;               // Reference: the base is written back after the first store
			first = false;
			ticks += 2;
			addr += 4;
		}
		if (op & 0x8000)
		{
			store32(addr, r[15] + 4);
			ticks += 2;
			if (wb)
				r[rn] = temp;
		}
		return;
	}
	for (u32 m = op & 0x7FFF; m; m &= m - 1)
	{
		r[slot(__builtin_ctz(m))] = load32(addr);
		ticks += 2;
		addr += 4;
	}
	if (op & 0x8000)
	{
		r[15] = load32(addr);
		ticks += 3;
		if (user)
		{
			if (wb && !(op & (1u << rn)))
				r[rn] = temp;
			switch_mode(r[R_SPSR] & 0x1F, false);
			branch_to(r[15] & ~3u);
			return;
		}
		branch_to(r[15]);                  // Reference: not aligned
	}
	if (wb && !(op & (1u << rn)))
		r[rn] = temp;
}

} // namespace arm7
