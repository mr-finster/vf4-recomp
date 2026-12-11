// The ARM7's code compiled to native code (sljit), for run(): the interpreter's results, instruction for
// instruction, faster.
//
// Sound RAM's first 64 KB (the sound driver's code) is cut into 1 KB chunks. A chunk is compiled from the
// instructions in it the interpreter has run, once it has run enough of them, and again when it runs new ones.
// Each instruction's code starts as the interpreter's loop does (out when the ticks have run out), checks that its
// word is still the one compiled (sound RAM is written by both CPUs, the DMA and the DSP: a changed word goes back to
// the interpreter until its chunk is compiled again), sets the PC slots, adds its ticks and tests its condition.
// The ARM's registers stay in the register file (Cpu::r), so compiled code and the interpreter hand over at any
// instruction. Branches, data processing with an immediate or a register shifted by an immediate, single and
// block loads and stores, and MRS are compiled; anything else calls the interpreter's handler for that instruction.
// After a call (and after a bus access outside sound RAM, which may raise the FIQ or change the ticks) the FIQ line
// is looked at, as the interpreter's loop would; a changed PC goes on through the table of compiled instructions.
//
// Every chunk's function is entered the same way (the same registers and stack), so code jumps from one chunk's
// instructions straight into another's.
#include "arm7.h"

#ifndef SLJIT_CONFIG_AUTO
#define SLJIT_CONFIG_AUTO 1
#endif
#include "../../third_party/sljit/sljitLir.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <vector>

namespace arm7 {

namespace {

constexpr u32 REGION = 0x10000;          // compiled: instructions below this
constexpr u32 CHUNK = 0x400;             // compiled together
constexpr u32 CHUNKS = REGION / CHUNK;
constexpr u32 COMPILE_AFTER = 1024;      // instructions a chunk runs interpreted, new ones among them, before it's compiled
// (the stack: what a transfer keeps across a bus call: the written-back base, a block transfer's first address)
constexpr sljit_sw L_MOVED = 0, L_ADDR = 4;

// Per condition code, a bit per value of the flags nibble (as arm7.cpp's)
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
		default: ok = false; break;
		}
		if (ok)
			m |= (u16)(1u << f);
	}
	return m;
}

u32 ror(u32 v, u32 n) { n &= 31; return n ? (v >> n) | (v << (32 - n)) : v; }

// The bus, for accesses outside sound RAM
u32 bus_read8(Cpu *c, u32 a) { return c->bus->read8(a); }
u32 bus_read32(Cpu *c, u32 a) { return c->bus->read32(a); }
void bus_write8(Cpu *c, u32 a, u32 v) { c->bus->write8(a, (u8)v); }
void bus_write32(Cpu *c, u32 a, u32 v) { c->bus->write32(a, v); }

using Entry = sljit_s32 (*)(Cpu *, void *);   // from a compiled instruction: 0 out, 1 out at a changed word

// What compiles natively
enum Kind { FALLBACK, DP, TRANSFER, BRANCH, BLOCK, MRS };
Kind kind(u32 op, u32 &form)
{
	const u32 hi = (op >> 20) & 0xFF, lo = (op >> 4) & 15;
	const int rd = (op >> 12) & 15;
	form = 0;
	switch (hi >> 5)
	{
	case 0:
		if (hi == 0x10 && lo == 0)
			return ((op >> 12) & 15) == 15 ? FALLBACK : MRS;   // MRS from the CPSR
		if ((lo & 1) || (hi & 0x19) == 0x10)      // shift by a register, multiplies, PSR transfers, the rest
			return FALLBACK;
		form = 1 + ((lo >> 1) & 3);
		return rd == 15 ? FALLBACK : DP;
	case 1:
		if (hi == 0x30 || hi == 0x32 || hi == 0x34 || hi == 0x36)
			return FALLBACK;
		return rd == 15 ? FALLBACK : DP;
	case 2:
		return (rd == 15 && (hi & 1)) ? FALLBACK : TRANSFER;   // (a load to the PC branches)
	case 3:
		if (lo & 1)
			return FALLBACK;
		form = 1 + ((lo >> 1) & 3);
		return (rd == 15 && (hi & 1)) ? FALLBACK : TRANSFER;
	case 4:
		// LDM, STM without the S bit, a base other than the PC, and registers listed
		return (hi & 4) || ((op >> 16) & 15) == 15 || !(op & 0xFFFF) ? FALLBACK : BLOCK;
	case 5:
		return BRANCH;
	default:
		return FALLBACK;
	}
}

} // namespace

struct Cpu::Jit
{
	struct Chunk
	{
		void *code = nullptr;
		u32 ran = 0;                       // instructions run interpreted since it was last compiled
		bool fresh = false;                // new instructions run (or a word changed) since then
	};
	Chunk chunks[CHUNKS];
	std::vector<void *> table = std::vector<void *>(REGION / 4);   // each compiled instruction's code
	std::vector<u8> seen = std::vector<u8>(REGION / 4);            // run at least once
	// what the code was compiled against
	const u8 *code = nullptr;
	u8 *ram = nullptr;
	u32 ram_size = 0, ram_addr_mask = 0, code_mask = 0;
	u32 *ram_gen = nullptr;
	const u32 *ram_gen_now = nullptr;

	~Jit() { clear(); }
	void clear()
	{
		for (Chunk &c : chunks)
		{
			if (c.code) sljit_free_code(c.code, nullptr);
			c = Chunk{};
		}
		std::fill(table.begin(), table.end(), nullptr);
	}
	bool same(const Bus &b) const
	{
		return b.code == code && b.ram == ram && b.ram_size == ram_size && b.ram_addr_mask == ram_addr_mask &&
		       b.code_mask == code_mask && b.ram_gen == ram_gen && b.ram_gen_now == ram_gen_now;
	}
	void take(const Bus &b)
	{
		clear();
		std::fill(seen.begin(), seen.end(), 0);
		code = b.code, ram = b.ram, ram_size = b.ram_size, ram_addr_mask = b.ram_addr_mask, code_mask = b.code_mask;
		ram_gen = b.ram_gen, ram_gen_now = b.ram_gen_now;
	}
};

// One compilation: a chunk's instructions (or one, for tools/armcheck)
struct JitBuilder
{
	Cpu &cpu;
	Cpu::Jit &j;
	sljit_compiler *C = nullptr;
	// S0 the CPU, S1 the ticks (in cpu.ticks across calls and out)
	static constexpr sljit_s32 CPU = SLJIT_S0, TICKS = SLJIT_S1;
	sljit_sw r_off = 0, ticks_off = 0;
	std::vector<sljit_jump *> to_exit, to_stale, to_dispatch;
	std::vector<std::pair<sljit_jump *, u32>> to_label;   // branches within the chunk
	std::vector<sljit_label *> labels;                    // per word of the chunk
	u32 lo = 0, hi = 0;
	bool checks = true;                                   // the ticks and the word checked (not for armcheck)

	sljit_sw mode_off = 0, irq_off = 0, fiq_off = 0;

	JitBuilder(Cpu &cpu, Cpu::Jit &j) : cpu(cpu), j(j)
	{
		auto off = [&](const void *m) { return (sljit_sw)((const char *)m - (const char *)&cpu); };
		r_off = off(cpu.r);
		ticks_off = off(&cpu.ticks);
		mode_off = off(&cpu.mode);
		irq_off = off(&cpu.irq_enable);
		fiq_off = off(&cpu.fiq_enable);
	}

	static sljit_sw imm(u32 v) { return (sljit_sw)(s32)v; }
	void op1(sljit_s32 op, sljit_s32 d, sljit_sw dw, sljit_s32 a, sljit_sw aw) { sljit_emit_op1(C, op, d, dw, a, aw); }
	void op2(sljit_s32 op, sljit_s32 d, sljit_sw dw, sljit_s32 a, sljit_sw aw, sljit_s32 b, sljit_sw bw)
	{
		sljit_emit_op2(C, op, d, dw, a, aw, b, bw);
	}
	void ldr(sljit_s32 reg, int i) { op1(SLJIT_MOV32, reg, 0, SLJIT_MEM1(CPU), r_off + 4 * i); }
	void str(int i, sljit_s32 reg) { op1(SLJIT_MOV32, SLJIT_MEM1(CPU), r_off + 4 * i, reg, 0); }
	void sti(int i, u32 v) { op1(SLJIT_MOV32, SLJIT_MEM1(CPU), r_off + 4 * i, SLJIT_IMM, imm(v)); }
	void add_ticks(int n) { op2(SLJIT_ADD32, TICKS, 0, TICKS, 0, SLJIT_IMM, n); }
	void sync() { op1(SLJIT_MOV32, SLJIT_MEM1(CPU), ticks_off, TICKS, 0); }
	void reload() { op1(SLJIT_MOV32, TICKS, 0, SLJIT_MEM1(CPU), ticks_off); }
	void call(sljit_s32 types, void *fn) { sljit_emit_icall(C, SLJIT_CALL, types, SLJIT_IMM, SLJIT_FUNC_ADDR(fn)); }
	// out to run_jit when the FIQ line is up (its loop takes the interrupt)
	void fiq_check()
	{
		ldr(SLJIT_R0, R_FIQ_PENDING);
		to_exit.push_back(sljit_emit_cmp(C, SLJIT_NOT_EQUAL | SLJIT_32, SLJIT_R0, 0, SLJIT_IMM, 0));
	}
	// reg = C (0 or 1)
	void load_c(sljit_s32 reg)
	{
		ldr(reg, R_FLAGS);
		op2(SLJIT_LSHR32, reg, 0, reg, 0, SLJIT_IMM, 29);
		op2(SLJIT_AND32, reg, 0, reg, 0, SLJIT_IMM, 1);
	}

	// entry(cpu, target): the ticks loaded, then to the instruction's code. Every chunk's function is entered with
	// this one frame (registers and stack), and must be: code jumps from one chunk's instructions straight into
	// another's (the table, the dispatch) and leaves through that one's return, which undoes its own frame.
	static constexpr sljit_s32 FRAME_SCRATCHES = 5, FRAME_SAVEDS = 2, FRAME_LOCALS = 16;
	void enter()
	{
		sljit_emit_enter(C, 0, SLJIT_ARGS2(32, P, W), FRAME_SCRATCHES, FRAME_SAVEDS, FRAME_LOCALS);
		op1(SLJIT_MOV, SLJIT_R0, 0, TICKS, 0);
		reload();
		sljit_emit_ijump(C, SLJIT_JUMP, SLJIT_R0, 0);
	}

	// The end: out (0), out at a changed word (1), and the table of compiled instructions for a PC set elsewhere
	void tail()
	{
		sljit_label *exit = sljit_emit_label(C);
		sync();
		sljit_emit_return(C, SLJIT_MOV32, SLJIT_IMM, 0);
		sljit_label *stale = sljit_emit_label(C);
		sync();
		sljit_emit_return(C, SLJIT_MOV32, SLJIT_IMM, 1);
		sljit_label *dispatch = sljit_emit_label(C);
		ldr(SLJIT_R0, R_NEXT_PC);
		sljit_set_label(sljit_emit_cmp(C, SLJIT_GREATER_EQUAL | SLJIT_32, SLJIT_R0, 0, SLJIT_IMM, REGION), exit);
		sljit_emit_op2u(C, SLJIT_AND32 | SLJIT_SET_Z, SLJIT_R0, 0, SLJIT_IMM, 3);
		sljit_set_label(sljit_emit_jump(C, SLJIT_NOT_ZERO), exit);
		op1(SLJIT_MOV_U32, SLJIT_R0, 0, SLJIT_R0, 0);
		op2(SLJIT_LSHR, SLJIT_R0, 0, SLJIT_R0, 0, SLJIT_IMM, 2);
		op1(SLJIT_MOV, SLJIT_R1, 0, SLJIT_IMM, (sljit_sw)j.table.data());
		op1(SLJIT_MOV, SLJIT_R0, 0, SLJIT_MEM2(SLJIT_R1, SLJIT_R0), SLJIT_WORD_SHIFT);
		sljit_set_label(sljit_emit_cmp(C, SLJIT_EQUAL, SLJIT_R0, 0, SLJIT_IMM, 0), exit);
		sljit_emit_ijump(C, SLJIT_JUMP, SLJIT_R0, 0);
		for (sljit_jump *x : to_exit) sljit_set_label(x, exit);
		for (sljit_jump *x : to_stale) sljit_set_label(x, stale);
		for (sljit_jump *x : to_dispatch) sljit_set_label(x, dispatch);
		for (auto &[x, t] : to_label) sljit_set_label(x, labels[(t - lo) >> 2]);
	}

	// ---- data processing, with an immediate (form 0) or a register shifted by an immediate (1-4); Rd not the PC

	void data_processing(u32 op, u32 opc, bool s, u32 form)
	{
		const int rn = (op >> 16) & 15, rd = (op >> 12) & 15, rm = op & 15;
		const bool logical = opc <= 1 || opc == 8 || opc == 9 || opc >= 12;
		const bool want_c = s && logical;
		// the operand in R1, the shifter's carry in R2 when it's wanted
		if (form == 0)
		{
			const u32 shift = (op >> 7) & 0x1E, v = op & 0xFF;
			op1(SLJIT_MOV32, SLJIT_R1, 0, SLJIT_IMM, imm(ror(v, shift)));
			if (want_c)
			{
				if (shift)
					op1(SLJIT_MOV32, SLJIT_R2, 0, SLJIT_IMM, (v >> (shift - 1)) & 1);
				else
					load_c(SLJIT_R2);
			}
		}
		else
		{
			const u32 shift = (op >> 7) & 31;
			ldr(SLJIT_R3, rm);
			auto carry_bit = [&](sljit_s32 shop, u32 n) {
				op2(shop, SLJIT_R2, 0, SLJIT_R3, 0, SLJIT_IMM, n);
				op2(SLJIT_AND32, SLJIT_R2, 0, SLJIT_R2, 0, SLJIT_IMM, 1);
			};
			switch (form - 1)
			{
			case 0:   // LSL
				if (shift)
				{
					if (want_c) carry_bit(SLJIT_LSHR32, 32 - shift);
					op2(SLJIT_SHL32, SLJIT_R1, 0, SLJIT_R3, 0, SLJIT_IMM, shift);
				}
				else
				{
					if (want_c) load_c(SLJIT_R2);
					op1(SLJIT_MOV32, SLJIT_R1, 0, SLJIT_R3, 0);
				}
				break;
			case 1:   // LSR
				if (shift)
				{
					if (want_c) carry_bit(SLJIT_LSHR32, shift - 1);
					op2(SLJIT_LSHR32, SLJIT_R1, 0, SLJIT_R3, 0, SLJIT_IMM, shift);
				}
				else
				{
					if (want_c) op2(SLJIT_LSHR32, SLJIT_R2, 0, SLJIT_R3, 0, SLJIT_IMM, 31);
					op1(SLJIT_MOV32, SLJIT_R1, 0, SLJIT_IMM, 0);
				}
				break;
			case 2:   // ASR
				if (shift)
				{
					if (want_c) carry_bit(SLJIT_ASHR32, shift - 1);
					op2(SLJIT_ASHR32, SLJIT_R1, 0, SLJIT_R3, 0, SLJIT_IMM, shift);
				}
				else
				{
					if (want_c) op2(SLJIT_LSHR32, SLJIT_R2, 0, SLJIT_R3, 0, SLJIT_IMM, 31);
					op2(SLJIT_ASHR32, SLJIT_R1, 0, SLJIT_R3, 0, SLJIT_IMM, 31);
				}
				break;
			default:  // ROR, or RRX
				if (shift)
				{
					if (want_c) carry_bit(SLJIT_LSHR32, shift - 1);
					op2(SLJIT_ROTR32, SLJIT_R1, 0, SLJIT_R3, 0, SLJIT_IMM, shift);
				}
				else
				{
					if (want_c) op2(SLJIT_AND32, SLJIT_R2, 0, SLJIT_R3, 0, SLJIT_IMM, 1);
					load_c(SLJIT_R0);
					op2(SLJIT_SHL32, SLJIT_R0, 0, SLJIT_R0, 0, SLJIT_IMM, 31);
					op2(SLJIT_LSHR32, SLJIT_R1, 0, SLJIT_R3, 0, SLJIT_IMM, 1);
					op2(SLJIT_OR32, SLJIT_R1, 0, SLJIT_R1, 0, SLJIT_R0, 0);
				}
				break;
			}
		}

		// Rn in R0; the result in R3; for the arithmetic ones with S the carry in R2 and the overflow in R4
		if (opc != 0xD && opc != 0xF)
			ldr(SLJIT_R0, rn);
		// x + y (+ C): the carry out of bit 31 from the sum in 64 bits; the overflow (~(x ^ y) & (x ^ res)) >> 31
		auto add = [&](sljit_s32 x, sljit_s32 y, bool cin) {
			if (!s)
			{
				op2(SLJIT_ADD32, SLJIT_R3, 0, x, 0, y, 0);
				if (cin)
				{
					load_c(SLJIT_R4);
					op2(SLJIT_ADD32, SLJIT_R3, 0, SLJIT_R3, 0, SLJIT_R4, 0);
				}
				return;
			}
			op1(SLJIT_MOV_U32, SLJIT_R2, 0, x, 0);
			op1(SLJIT_MOV_U32, SLJIT_R4, 0, y, 0);
			op2(SLJIT_ADD, SLJIT_R2, 0, SLJIT_R2, 0, SLJIT_R4, 0);
			if (cin)
			{
				load_c(SLJIT_R4);
				op1(SLJIT_MOV_U32, SLJIT_R4, 0, SLJIT_R4, 0);
				op2(SLJIT_ADD, SLJIT_R2, 0, SLJIT_R2, 0, SLJIT_R4, 0);
			}
			op1(SLJIT_MOV32, SLJIT_R3, 0, SLJIT_R2, 0);
			op2(SLJIT_LSHR, SLJIT_R2, 0, SLJIT_R2, 0, SLJIT_IMM, 32);
			op1(SLJIT_MOV32, SLJIT_R2, 0, SLJIT_R2, 0);
			op2(SLJIT_XOR32, SLJIT_R4, 0, x, 0, y, 0);
			op2(SLJIT_XOR32, SLJIT_R4, 0, SLJIT_R4, 0, SLJIT_IMM, -1);
			op2(SLJIT_XOR32, x, 0, x, 0, SLJIT_R3, 0);
			op2(SLJIT_AND32, SLJIT_R4, 0, SLJIT_R4, 0, x, 0);
			op2(SLJIT_LSHR32, SLJIT_R4, 0, SLJIT_R4, 0, SLJIT_IMM, 31);
		};
		// x - y (- !C): the carry is no borrow, from the difference in 64 bits; the overflow ((x ^ y) & (x ^ res)) >> 31
		auto sub = [&](sljit_s32 x, sljit_s32 y, bool bin) {
			if (!s)
			{
				op2(SLJIT_SUB32, SLJIT_R3, 0, x, 0, y, 0);
				if (bin)
				{
					load_c(SLJIT_R4);
					op2(SLJIT_XOR32, SLJIT_R4, 0, SLJIT_R4, 0, SLJIT_IMM, 1);
					op2(SLJIT_SUB32, SLJIT_R3, 0, SLJIT_R3, 0, SLJIT_R4, 0);
				}
				return;
			}
			op1(SLJIT_MOV_U32, SLJIT_R2, 0, x, 0);
			op1(SLJIT_MOV_U32, SLJIT_R4, 0, y, 0);
			op2(SLJIT_SUB, SLJIT_R2, 0, SLJIT_R2, 0, SLJIT_R4, 0);
			if (bin)
			{
				load_c(SLJIT_R4);
				op2(SLJIT_XOR32, SLJIT_R4, 0, SLJIT_R4, 0, SLJIT_IMM, 1);
				op1(SLJIT_MOV_U32, SLJIT_R4, 0, SLJIT_R4, 0);
				op2(SLJIT_SUB, SLJIT_R2, 0, SLJIT_R2, 0, SLJIT_R4, 0);
			}
			op1(SLJIT_MOV32, SLJIT_R3, 0, SLJIT_R2, 0);
			op2(SLJIT_LSHR, SLJIT_R2, 0, SLJIT_R2, 0, SLJIT_IMM, 63);
			op1(SLJIT_MOV32, SLJIT_R2, 0, SLJIT_R2, 0);
			op2(SLJIT_XOR32, SLJIT_R2, 0, SLJIT_R2, 0, SLJIT_IMM, 1);
			op2(SLJIT_XOR32, SLJIT_R4, 0, x, 0, y, 0);
			op2(SLJIT_XOR32, x, 0, x, 0, SLJIT_R3, 0);
			op2(SLJIT_AND32, SLJIT_R4, 0, SLJIT_R4, 0, x, 0);
			op2(SLJIT_LSHR32, SLJIT_R4, 0, SLJIT_R4, 0, SLJIT_IMM, 31);
		};
		bool write = true;
		switch (opc)
		{
		case 0x0: op2(SLJIT_AND32, SLJIT_R3, 0, SLJIT_R0, 0, SLJIT_R1, 0); break;      // AND
		case 0x1: op2(SLJIT_XOR32, SLJIT_R3, 0, SLJIT_R0, 0, SLJIT_R1, 0); break;      // EOR
		case 0x2: sub(SLJIT_R0, SLJIT_R1, false); break;                              // SUB
		case 0x3: sub(SLJIT_R1, SLJIT_R0, false); break;                              // RSB
		case 0x4: add(SLJIT_R0, SLJIT_R1, false); break;                              // ADD
		case 0x5: add(SLJIT_R0, SLJIT_R1, true); break;                               // ADC
		case 0x6: sub(SLJIT_R0, SLJIT_R1, true); break;                               // SBC
		case 0x7: sub(SLJIT_R1, SLJIT_R0, true); break;                               // RSC
		case 0x8: op2(SLJIT_AND32, SLJIT_R3, 0, SLJIT_R0, 0, SLJIT_R1, 0); write = false; break;   // TST
		case 0x9: op2(SLJIT_XOR32, SLJIT_R3, 0, SLJIT_R0, 0, SLJIT_R1, 0); write = false; break;   // TEQ
		case 0xA: sub(SLJIT_R0, SLJIT_R1, false); write = false; break;               // CMP
		case 0xB: add(SLJIT_R0, SLJIT_R1, false); write = false; break;               // CMN
		case 0xC: op2(SLJIT_OR32, SLJIT_R3, 0, SLJIT_R0, 0, SLJIT_R1, 0); break;       // ORR
		case 0xD: op1(SLJIT_MOV32, SLJIT_R3, 0, SLJIT_R1, 0); break;                   // MOV
		case 0xE:                                                                      // BIC
			op2(SLJIT_XOR32, SLJIT_R1, 0, SLJIT_R1, 0, SLJIT_IMM, -1);
			op2(SLJIT_AND32, SLJIT_R3, 0, SLJIT_R0, 0, SLJIT_R1, 0);
			break;
		default: op2(SLJIT_XOR32, SLJIT_R3, 0, SLJIT_R1, 0, SLJIT_IMM, -1); break;     // MVN
		}
		if (write)
			str(rd, SLJIT_R3);
		if (s)
		{
			// N, Z, C, and V unless logical, in one write
			ldr(SLJIT_R0, R_FLAGS);
			op2(SLJIT_AND32, SLJIT_R0, 0, SLJIT_R0, 0, SLJIT_IMM, logical ? 0x1FFFFFFF : 0x0FFFFFFF);
			op2(SLJIT_AND32, SLJIT_R1, 0, SLJIT_R3, 0, SLJIT_IMM, imm(0x80000000u));
			op2(SLJIT_OR32, SLJIT_R0, 0, SLJIT_R0, 0, SLJIT_R1, 0);
			sljit_emit_op2u(C, SLJIT_SUB32 | SLJIT_SET_Z, SLJIT_R3, 0, SLJIT_IMM, 0);
			sljit_emit_op_flags(C, SLJIT_MOV32, SLJIT_R1, 0, SLJIT_ZERO);
			op2(SLJIT_SHL32, SLJIT_R1, 0, SLJIT_R1, 0, SLJIT_IMM, 30);
			op2(SLJIT_OR32, SLJIT_R0, 0, SLJIT_R0, 0, SLJIT_R1, 0);
			op2(SLJIT_SHL32, SLJIT_R2, 0, SLJIT_R2, 0, SLJIT_IMM, 29);
			op2(SLJIT_OR32, SLJIT_R0, 0, SLJIT_R0, 0, SLJIT_R2, 0);
			if (!logical)
			{
				op2(SLJIT_SHL32, SLJIT_R4, 0, SLJIT_R4, 0, SLJIT_IMM, 28);
				op2(SLJIT_OR32, SLJIT_R0, 0, SLJIT_R0, 0, SLJIT_R4, 0);
			}
			str(R_FLAGS, SLJIT_R0);
		}
	}

	// ---- memory: sound RAM directly where the bus has it (as Cpu::load8 and the rest), the bus otherwise

	// R0 = the byte or word at the address in R3 (an unaligned word rotated)
	void load(bool byte)
	{
		sljit_jump *slow = nullptr, *done = nullptr;
		if (j.ram)
		{
			op2(SLJIT_AND32, SLJIT_R0, 0, SLJIT_R3, 0, SLJIT_IMM, imm(j.ram_addr_mask));
			slow = sljit_emit_cmp(C, SLJIT_GREATER_EQUAL | SLJIT_32, SLJIT_R0, 0, SLJIT_IMM, imm(j.ram_size));
			op1(SLJIT_MOV_U32, SLJIT_R0, 0, SLJIT_R0, 0);
			op1(SLJIT_MOV, SLJIT_R4, 0, SLJIT_IMM, (sljit_sw)j.ram);
			if (byte)
				op1(SLJIT_MOV32_U8, SLJIT_R0, 0, SLJIT_MEM2(SLJIT_R4, SLJIT_R0), 0);
			else
			{
				op2(SLJIT_AND, SLJIT_R1, 0, SLJIT_R0, 0, SLJIT_IMM, (sljit_sw)0xFFFFFFFCu);
				op1(SLJIT_MOV32, SLJIT_R1, 0, SLJIT_MEM2(SLJIT_R4, SLJIT_R1), 0);
				op1(SLJIT_MOV32, SLJIT_R0, 0, SLJIT_R0, 0);
				op2(SLJIT_AND32, SLJIT_R0, 0, SLJIT_R0, 0, SLJIT_IMM, 3);
				op2(SLJIT_SHL32, SLJIT_R0, 0, SLJIT_R0, 0, SLJIT_IMM, 3);
				op2(SLJIT_ROTR32, SLJIT_R0, 0, SLJIT_R1, 0, SLJIT_R0, 0);
			}
			done = sljit_emit_jump(C, SLJIT_JUMP);
			sljit_set_label(slow, sljit_emit_label(C));
		}
		sync();
		op1(SLJIT_MOV, SLJIT_R0, 0, CPU, 0);
		op1(SLJIT_MOV32, SLJIT_R1, 0, SLJIT_R3, 0);
		call(SLJIT_ARGS2(32, P, 32), byte ? (void *)bus_read8 : (void *)bus_read32);
		reload();
		if (done)
			sljit_set_label(done, sljit_emit_label(C));
	}

	// the byte (low 8 bits) or word in R1 to the address in R3
	void store(bool byte)
	{
		sljit_jump *slow = nullptr, *done = nullptr;
		if (j.ram)
		{
			op2(SLJIT_AND32, SLJIT_R0, 0, SLJIT_R3, 0, SLJIT_IMM, imm(j.ram_addr_mask));
			slow = sljit_emit_cmp(C, SLJIT_GREATER_EQUAL | SLJIT_32, SLJIT_R0, 0, SLJIT_IMM, imm(j.ram_size));
			op1(SLJIT_MOV_U32, SLJIT_R0, 0, SLJIT_R0, 0);
			op1(SLJIT_MOV, SLJIT_R4, 0, SLJIT_IMM, (sljit_sw)j.ram);
			if (byte)
				op1(SLJIT_MOV_U8, SLJIT_MEM2(SLJIT_R4, SLJIT_R0), 0, SLJIT_R1, 0);
			else
			{
				op2(SLJIT_AND, SLJIT_R2, 0, SLJIT_R0, 0, SLJIT_IMM, (sljit_sw)0xFFFFFFFCu);
				op1(SLJIT_MOV32, SLJIT_MEM2(SLJIT_R4, SLJIT_R2), 0, SLJIT_R1, 0);
			}
			if (j.ram_gen)
			{
				op2(SLJIT_LSHR, SLJIT_R0, 0, SLJIT_R0, 0, SLJIT_IMM, 12);
				op1(SLJIT_MOV32, SLJIT_R2, 0, SLJIT_MEM0(), (sljit_sw)j.ram_gen_now);
				op1(SLJIT_MOV, SLJIT_R4, 0, SLJIT_IMM, (sljit_sw)j.ram_gen);
				op1(SLJIT_MOV32, SLJIT_MEM2(SLJIT_R4, SLJIT_R0), 2, SLJIT_R2, 0);
			}
			done = sljit_emit_jump(C, SLJIT_JUMP);
			sljit_set_label(slow, sljit_emit_label(C));
		}
		sync();
		op1(SLJIT_MOV32, SLJIT_R2, 0, SLJIT_R1, 0);
		op1(SLJIT_MOV32, SLJIT_R1, 0, SLJIT_R3, 0);
		op1(SLJIT_MOV, SLJIT_R0, 0, CPU, 0);
		call(SLJIT_ARGS3V(P, 32, 32), byte ? (void *)bus_write8 : (void *)bus_write32);
		reload();
		if (done)
			sljit_set_label(done, sljit_emit_label(C));
	}

	// LDR, STR, LDRB, STRB (not a load to the PC), in the interpreter's order; form as data_processing's
	void single_transfer(u32 op, bool pre, bool up, bool byte, bool wb, bool ld, u32 form)
	{
		const int rn = (op >> 16) & 15, rd = (op >> 12) & 15;
		// the offset in R1
		if (form == 0)
			op1(SLJIT_MOV32, SLJIT_R1, 0, SLJIT_IMM, op & 0xFFF);
		else
		{
			const u32 shift = (op >> 7) & 31;
			ldr(SLJIT_R1, op & 15);
			switch (form - 1)
			{
			case 0:
				if (shift) op2(SLJIT_SHL32, SLJIT_R1, 0, SLJIT_R1, 0, SLJIT_IMM, shift);
				break;
			case 1:
				if (shift) op2(SLJIT_LSHR32, SLJIT_R1, 0, SLJIT_R1, 0, SLJIT_IMM, shift);
				else op1(SLJIT_MOV32, SLJIT_R1, 0, SLJIT_IMM, 0);   // Reference: LSR #0 gives 0 here
				break;
			case 2:
				op2(SLJIT_ASHR32, SLJIT_R1, 0, SLJIT_R1, 0, SLJIT_IMM, shift ? shift : 31);
				break;
			default:
				if (shift) op2(SLJIT_ROTR32, SLJIT_R1, 0, SLJIT_R1, 0, SLJIT_IMM, shift);
				else
				{
					load_c(SLJIT_R0);
					op2(SLJIT_SHL32, SLJIT_R0, 0, SLJIT_R0, 0, SLJIT_IMM, 31);
					op2(SLJIT_LSHR32, SLJIT_R1, 0, SLJIT_R1, 0, SLJIT_IMM, 1);
					op2(SLJIT_OR32, SLJIT_R1, 0, SLJIT_R1, 0, SLJIT_R0, 0);
				}
				break;
			}
		}
		// the base in R0, moved in R2, the address in R3
		ldr(SLJIT_R0, rn);
		op2(up ? SLJIT_ADD32 : SLJIT_SUB32, SLJIT_R2, 0, SLJIT_R0, 0, SLJIT_R1, 0);
		op1(SLJIT_MOV32, SLJIT_R3, 0, pre ? SLJIT_R2 : SLJIT_R0, 0);
		if (!ld)
		{
			if (pre && wb)
				str(rn, SLJIT_R2);                 // Reference: written back before the store
			if (!pre)
				op1(SLJIT_MOV32, SLJIT_MEM1(SLJIT_SP), L_MOVED, SLJIT_R2, 0);
			ldr(SLJIT_R1, rd);
			store(byte);
			if (!pre)
			{
				op1(SLJIT_MOV32, SLJIT_R0, 0, SLJIT_MEM1(SLJIT_SP), L_MOVED);
				str(rn, SLJIT_R0);
			}
			add_ticks(3);
			return;
		}
		const bool back = rd != rn && (!pre || wb);
		if (back)
			op1(SLJIT_MOV32, SLJIT_MEM1(SLJIT_SP), L_MOVED, SLJIT_R2, 0);
		load(byte);
		str(rd, SLJIT_R0);
		if (back)
		{
			op1(SLJIT_MOV32, SLJIT_R1, 0, SLJIT_MEM1(SLJIT_SP), L_MOVED);
			str(rn, SLJIT_R1);
		}
		add_ticks(4);
	}

	// LDM, STM (no S bit), in the interpreter's order; false: it loaded the PC (gone through the table after)
	bool block_transfer(u32 op)
	{
		const bool pre = op & (1 << 24), up = op & (1 << 23), wb = op & (1 << 21), ld = op & (1 << 20);
		const int rn = (op >> 16) & 15;
		const u32 n = (u32)__builtin_popcount(op & 0xFFFF);
		// the base moved (temp) and the first address, as offsets from the base
		const u32 temp = up ? 4 * n : 0u - 4 * n;
		const u32 first = up ? (pre ? 4u : 0u) : (pre ? temp : temp + 4);
		ldr(SLJIT_R0, rn);
		op2(SLJIT_ADD32, SLJIT_R1, 0, SLJIT_R0, 0, SLJIT_IMM, imm(first));
		op2(SLJIT_AND32, SLJIT_R1, 0, SLJIT_R1, 0, SLJIT_IMM, imm(~3u));
		op1(SLJIT_MOV32, SLJIT_MEM1(SLJIT_SP), L_ADDR, SLJIT_R1, 0);
		op2(SLJIT_ADD32, SLJIT_R0, 0, SLJIT_R0, 0, SLJIT_IMM, imm(temp));
		op1(SLJIT_MOV32, SLJIT_MEM1(SLJIT_SP), L_MOVED, SLJIT_R0, 0);
		add_ticks(2);
		auto address = [&](u32 k) {   // R3 = the k-th address
			op1(SLJIT_MOV32, SLJIT_R3, 0, SLJIT_MEM1(SLJIT_SP), L_ADDR);
			if (k) op2(SLJIT_ADD32, SLJIT_R3, 0, SLJIT_R3, 0, SLJIT_IMM, 4 * k);
		};
		auto write_back = [&] {
			op1(SLJIT_MOV32, SLJIT_R0, 0, SLJIT_MEM1(SLJIT_SP), L_MOVED);
			str(rn, SLJIT_R0);
		};
		u32 k = 0;
		if (!ld)
		{
			for (u32 m = op & 0x7FFF; m; m &= m - 1, k++)
			{
				address(k);
				ldr(SLJIT_R1, __builtin_ctz(m));
				store(false);
				if (k == 0 && wb)
					write_back();               // Reference: after the first store
				add_ticks(2);
			}
			if (op & 0x8000)
			{
				address(k);
				ldr(SLJIT_R1, 15);
				op2(SLJIT_ADD32, SLJIT_R1, 0, SLJIT_R1, 0, SLJIT_IMM, 4);
				store(false);
				add_ticks(2);
				if (wb)
					write_back();
			}
			return true;
		}
		for (u32 m = op & 0x7FFF; m; m &= m - 1, k++)
		{
			address(k);
			load(false);
			str(__builtin_ctz(m), SLJIT_R0);
			add_ticks(2);
		}
		if (op & 0x8000)
		{
			address(k);
			load(false);
			str(15, SLJIT_R0);
			add_ticks(3);
			// Reference: to the address loaded, not aligned
			str(R_NEXT_PC, SLJIT_R0);
			op2(SLJIT_ADD32, SLJIT_R0, 0, SLJIT_R0, 0, SLJIT_IMM, 4);
			str(R_PC, SLJIT_R0);
		}
		if (wb && !(op & (1u << rn)))
			write_back();
		return !(op & 0x8000);
	}

	// MRS Rd, CPSR: the CPSR word made up (update_cpsr), then read
	void mrs(u32 op)
	{
		ldr(SLJIT_R0, R_CPSR);
		op2(SLJIT_AND32, SLJIT_R0, 0, SLJIT_R0, 0, SLJIT_IMM, 0x40);
		ldr(SLJIT_R1, R_FLAGS);
		op2(SLJIT_AND32, SLJIT_R1, 0, SLJIT_R1, 0, SLJIT_IMM, imm(0xF0000000u));
		op2(SLJIT_OR32, SLJIT_R0, 0, SLJIT_R0, 0, SLJIT_R1, 0);
		op1(SLJIT_MOV32_U8, SLJIT_R1, 0, SLJIT_MEM1(CPU), fiq_off);
		op2(SLJIT_XOR32, SLJIT_R1, 0, SLJIT_R1, 0, SLJIT_IMM, 1);
		op2(SLJIT_SHL32, SLJIT_R1, 0, SLJIT_R1, 0, SLJIT_IMM, 6);
		op2(SLJIT_OR32, SLJIT_R0, 0, SLJIT_R0, 0, SLJIT_R1, 0);
		op1(SLJIT_MOV32_U8, SLJIT_R1, 0, SLJIT_MEM1(CPU), irq_off);
		op2(SLJIT_XOR32, SLJIT_R1, 0, SLJIT_R1, 0, SLJIT_IMM, 1);
		op2(SLJIT_SHL32, SLJIT_R1, 0, SLJIT_R1, 0, SLJIT_IMM, 7);
		op2(SLJIT_OR32, SLJIT_R0, 0, SLJIT_R0, 0, SLJIT_R1, 0);
		op1(SLJIT_MOV32, SLJIT_R1, 0, SLJIT_MEM1(CPU), mode_off);
		op2(SLJIT_AND32, SLJIT_R1, 0, SLJIT_R1, 0, SLJIT_IMM, 0x1F);
		op2(SLJIT_OR32, SLJIT_R0, 0, SLJIT_R0, 0, SLJIT_R1, 0);
		str(R_CPSR, SLJIT_R0);
		str((op >> 12) & 15, SLJIT_R0);
	}

	static bool compile(Cpu &cpu, Cpu::Jit &j, u32 k);

	// ---- one instruction at pc

	void insn(u32 pc, u32 op)
	{
		if (checks)
		{
			// the interpreter's loop: on while there are ticks left; the word still the one compiled
			to_exit.push_back(sljit_emit_cmp(C, SLJIT_SIG_GREATER_EQUAL | SLJIT_32, TICKS, 0, SLJIT_IMM, 0));
			op1(SLJIT_MOV32, SLJIT_R0, 0, SLJIT_MEM0(), (sljit_sw)(j.code + (pc & j.code_mask)));
			to_stale.push_back(sljit_emit_cmp(C, SLJIT_NOT_EQUAL | SLJIT_32, SLJIT_R0, 0, SLJIT_IMM, imm(op)));
		}
		sti(R_PC, pc + 8);
		sti(R_NEXT_PC, pc + 4);
		add_ticks(6);
		sljit_jump *skip = nullptr;
		const u32 cond = op >> 28;
		if (cond != 0xE)
		{
			ldr(SLJIT_R0, R_FLAGS);
			if (cond <= 1)
			{
				sljit_emit_op2u(C, SLJIT_AND32 | SLJIT_SET_Z, SLJIT_R0, 0, SLJIT_IMM, 1 << 30);
				skip = sljit_emit_jump(C, cond == 0 ? SLJIT_ZERO : SLJIT_NOT_ZERO);
			}
			else
			{
				op2(SLJIT_LSHR32, SLJIT_R0, 0, SLJIT_R0, 0, SLJIT_IMM, 28);
				op1(SLJIT_MOV32, SLJIT_R1, 0, SLJIT_IMM, cond_mask(cond));
				op2(SLJIT_LSHR32, SLJIT_R1, 0, SLJIT_R1, 0, SLJIT_R0, 0);
				sljit_emit_op2u(C, SLJIT_AND32 | SLJIT_SET_Z, SLJIT_R1, 0, SLJIT_IMM, 1);
				skip = sljit_emit_jump(C, SLJIT_ZERO);
			}
		}
		u32 form;
		switch (kind(op, form))
		{
		case BRANCH:
		{
			add_ticks(3);
			if (op & (1 << 24))
				sti(14, pc + 4);
			const u32 target = pc + 8 + (u32)((s32)(op << 8) >> 6);
			sti(R_PC, target + 4);
			sti(R_NEXT_PC, target);
			if (target >= lo && target < hi && labels[(target - lo) >> 2])
				to_label.push_back({sljit_emit_jump(C, SLJIT_JUMP), target});
			else
				to_dispatch.push_back(sljit_emit_jump(C, SLJIT_JUMP));
			break;
		}
		case DP:
			data_processing(op, (op >> 21) & 15, (op >> 20) & 1, form);
			break;
		case TRANSFER:
			single_transfer(op, op & (1 << 24), op & (1 << 23), op & (1 << 22), op & (1 << 21), op & (1 << 20), form);
			fiq_check();
			break;
		case BLOCK:
		{
			const bool on = block_transfer(op);
			fiq_check();
			if (!on)
				to_dispatch.push_back(sljit_emit_jump(C, SLJIT_JUMP));
			break;
		}
		case MRS:
			mrs(op);
			break;
		default:
			// the interpreter's handler; then the FIQ line, and the PC if it moved
			sync();
			op1(SLJIT_MOV, SLJIT_R0, 0, CPU, 0);
			op1(SLJIT_MOV32, SLJIT_R1, 0, SLJIT_IMM, imm(op));
			call(SLJIT_ARGS2V(P, 32), (void *)Cpu::handler(op));
			reload();
			fiq_check();
			ldr(SLJIT_R0, R_NEXT_PC);
			to_dispatch.push_back(sljit_emit_cmp(C, SLJIT_NOT_EQUAL | SLJIT_32, SLJIT_R0, 0, SLJIT_IMM, imm(pc + 4)));
			break;
		}
		if (skip)
			sljit_set_label(skip, sljit_emit_label(C));
	}
};

// ---------------------------------------------------------------------------------------------------------------

Cpu::Cpu() : jit(new Jit)
{
	if (getenv("VF4_ARM_NOJIT"))
		jit_on = false;
}

Cpu::~Cpu() = default;

// A chunk's seen instructions compiled; the table pointed at them
bool JitBuilder::compile(Cpu &cpu, Cpu::Jit &j, u32 k)
{
	JitBuilder b(cpu, j);
	b.lo = k * CHUNK;
	b.hi = b.lo + CHUNK;
	std::vector<u32> pcs;
	for (u32 pc = b.lo; pc < b.hi; pc += 4)
		if (j.seen[pc >> 2])
			pcs.push_back(pc);
	b.C = sljit_create_compiler(nullptr);
	if (!b.C)
		return false;
	b.labels.assign(CHUNK / 4, nullptr);
	b.enter();
	// (marked first, so branches within the chunk know which targets are here)
	for (u32 pc : pcs)
		b.labels[(pc - b.lo) >> 2] = (sljit_label *)1;
	for (size_t i = 0; i < pcs.size(); i++)
	{
		const u32 pc = pcs[i];
		sljit_label *l = sljit_emit_label(b.C);
		b.labels[(pc - b.lo) >> 2] = l;
		u32 op;
		memcpy(&op, j.code + (pc & j.code_mask), 4);
		b.insn(pc, op);
		// on to the next word: here, else through the table
		if (i + 1 == pcs.size() || pcs[i + 1] != pc + 4)
			b.to_dispatch.push_back(sljit_emit_jump(b.C, SLJIT_JUMP));
	}
	b.tail();
	void *code = sljit_generate_code(b.C, 0, nullptr);
	if (!code)
	{
		sljit_free_compiler(b.C);
		return false;
	}
	Cpu::Jit::Chunk &ch = j.chunks[k];
	if (ch.code)
		sljit_free_code(ch.code, nullptr);
	ch.code = code;
	std::fill(j.table.begin() + b.lo / 4, j.table.begin() + b.hi / 4, nullptr);
	for (u32 pc : pcs)
		j.table[pc >> 2] = (void *)sljit_get_label_addr(b.labels[(pc - b.lo) >> 2]);
	sljit_free_compiler(b.C);
	return true;
}

// run()'s loop with the compiled code: the interpreter where there is none
void Cpu::run_jit()
{
	Jit &j = *jit;
	if (!j.same(*bus))
		j.take(*bus);
	while (ticks < 0)
	{
		if (r[R_FIQ_PENDING])
			fiq();
		const u32 pc = r[R_NEXT_PC];
		if (pc < REGION && !(pc & 3))
		{
			Jit::Chunk &ch = j.chunks[pc / CHUNK];
			if (void *at = j.table[pc >> 2])
			{
				if (((Entry)ch.code)(this, at) == 1)
				{
					// a word changed: interpreted until its chunk is compiled again
					const u32 at_pc = r[R_NEXT_PC];
					j.table[at_pc >> 2] = nullptr;
					j.chunks[at_pc / CHUNK].fresh = true;
				}
				continue;
			}
			if (!j.seen[pc >> 2])
			{
				j.seen[pc >> 2] = 1;
				ch.fresh = true;
			}
			if (++ch.ran >= COMPILE_AFTER && ch.fresh)
			{
				ch.ran = 0;
				ch.fresh = false;
				if (JitBuilder::compile(*this, j, pc / CHUNK))
					continue;
			}
		}
		step();
	}
}

// tools/armcheck: execute(op) (PC slots as the case has them) through one instruction's compiled code
bool Cpu::jit_test(u32 op)
{
	Jit j;
	j.code = bus->code, j.ram = bus->ram, j.ram_size = bus->ram_size, j.ram_addr_mask = bus->ram_addr_mask;
	j.code_mask = bus->code_mask, j.ram_gen = bus->ram_gen, j.ram_gen_now = bus->ram_gen_now;
	JitBuilder b(*this, j);
	b.checks = false;
	const u32 pc = r[R_NEXT_PC] - 4;
	b.lo = b.hi = 0;
	b.C = sljit_create_compiler(nullptr);
	if (!b.C)
		return false;
	b.enter();
	sljit_label *l = sljit_emit_label(b.C);
	b.insn(pc, op);
	b.to_exit.push_back(sljit_emit_jump(b.C, SLJIT_JUMP));
	// (no table: the dispatch goes out)
	b.to_exit.insert(b.to_exit.end(), b.to_dispatch.begin(), b.to_dispatch.end());
	b.to_dispatch.clear();
	b.tail();
	void *code = sljit_generate_code(b.C, 0, nullptr);
	if (!code)
	{
		sljit_free_compiler(b.C);
		return false;
	}
	void *at = (void *)sljit_get_label_addr(l);
	sljit_free_compiler(b.C);
	((Entry)code)(this, at);
	sljit_free_code(code, nullptr);
	return true;
}

} // namespace arm7
