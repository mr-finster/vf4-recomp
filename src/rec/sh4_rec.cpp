// The SH-4 recompiler. See sh4_rec.h.
//
// One piece of native code for the whole program: a label at every instruction, entered at the one for PC. Each
// instruction does its work, takes its cycles off the count, and goes on: to the next instruction's code directly;
// through the dispatcher when the flow can't be known here (an indirect branch, or the interpreter's handler
// changed PC: a branch it ran, an exception); back to the interpreter's loop at the end of the slice or at code
// without a label.
//
// The CPU's state stays in sh4::State: the native code keeps nothing in registers from one instruction to the
// next, so it can stop after any instruction, as the interpreter does.
//
// Stage 1 (this file, for now): every instruction runs the interpreter's own handler (Cpu::step_handler), which
// also counts its cycles. That is correct by construction and is the frame the native forms are added to.
#include "sh4_rec.h"
#include "../../third_party/sljit/sljitLir.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <cstddef>
#include <cstdlib>
#include <map>
#include <string>

namespace sh4rec {

using sh4::Cpu;
using sh4::State;

namespace {

constexpr u32 RAM_SIZE = 0x2000000;

bool valid(u16 op) { return strcmp(sh4::info(op).name, "missing") != 0; }
u16 op_at(const u8 *ram, u32 off) { u16 v; memcpy(&v, ram + off, 2); return v; }

} // namespace

std::vector<u32> analyse(const u8 *ram, u32 mirror, const std::vector<u32> &seeds)
{
	std::vector<u8> seen(RAM_SIZE / 2, 0);
	std::vector<u32> work;
	for (u32 s : seeds)
		if ((s & 0xFE000000) == mirror && Cpu::in_ram(s))
			work.push_back(s & 0x1FFFFFF);
	while (!work.empty())
	{
		u32 a = work.back();
		work.pop_back();
		while (a < RAM_SIZE && !(a & 1) && !seen[a >> 1])
		{
			const u16 op = op_at(ram, a);
			if (!valid(op))
				break;
			seen[a >> 1] = 1;
			auto d12 = [&] { int d = op & 0xFFF; if (d & 0x800) d -= 0x1000; return a + 4 + (u32)(d * 2); };
			auto d8 = [&] { return a + 4 + (u32)((int8_t)(op & 0xFF) * 2); };
			bool stop = false;
			if ((op >> 12) == 0xA) { work.push_back(d12()); stop = true; }                  // bra
			else if ((op >> 12) == 0xB) work.push_back(d12());                              // bsr (returns to a + 4)
			else if ((op & 0xFD00) == 0x8900) work.push_back(d8());                         // bt, bf
			else if ((op & 0xFD00) == 0x8D00) work.push_back(d8());                         // bt/s, bf/s
			else if ((op & 0xF0FF) == 0x402B || (op & 0xF0FF) == 0x0023 || op == 0x000B || op == 0x002B)
				stop = true;                                                                // jmp, braf, rts, rte
			if (stop)
			{
				// the delay slot runs too
				const u32 s = a + 2;
				if (s < RAM_SIZE && !seen[s >> 1] && valid(op_at(ram, s)))
					seen[s >> 1] = 1;
				break;
			}
			a += 2;
		}
	}
	std::vector<u32> out;
	for (u32 i = 0; i < RAM_SIZE / 2; i++)
		if (seen[i])
			out.push_back(i * 2);
	return out;
}

// ---- what the native code calls ----

namespace {

// VF4_REC_PROFILE=1: the instructions the native code left to the interpreter's handler, counted
const bool PROFILE = getenv("VF4_REC_PROFILE") != nullptr;
u64 prof[0x10000];

void SLJIT_FUNC h_step(Cpu *c, sljit_u32 pc, sljit_u32 op)
{
	if (PROFILE) prof[op & 0xFFFF]++;
	c->step_handler(pc, (u16)op);
}


// Device accesses (outside main RAM): the bus, as the interpreter's
sljit_u32 SLJIT_FUNC h_r8(Cpu *c, sljit_u32 a) { return c->bus->read8(a); }
sljit_u32 SLJIT_FUNC h_r16(Cpu *c, sljit_u32 a) { return c->bus->read16(a); }
std::map<u32, u64> bus_reads;   // VF4_REC_PROFILE: device reads by address
sljit_u32 SLJIT_FUNC h_r32(Cpu *c, sljit_u32 a) { if (PROFILE) bus_reads[a]++; return c->bus->read32(a); }
void SLJIT_FUNC h_w8(Cpu *c, sljit_u32 a, sljit_u32 v) { c->bus->write8(a, (u8)v); }
void SLJIT_FUNC h_w16(Cpu *c, sljit_u32 a, sljit_u32 v) { c->bus->write16(a, (u16)v); }
std::map<u32, u64> bus_writes;   // VF4_REC_PROFILE: device writes by address
void SLJIT_FUNC h_w32(Cpu *c, sljit_u32 a, sljit_u32 v) { if (PROFILE) bus_writes[a]++; c->bus->write32(a, v); }
// The FPU operations the interpreter shares (sh4.h), called directly: the same code, so the same bits
void SLJIT_FUNC h_ftrc(State *s, sljit_u32 n) { sh4::fpu_ftrc(*s, n); }
void SLJIT_FUNC h_fsqrt(State *s, sljit_u32 n) { sh4::fpu_fsqrt(*s, n); }
void SLJIT_FUNC h_fsrra(State *s, sljit_u32 n) { sh4::fpu_fsrra(*s, n); }
void SLJIT_FUNC h_fsca(State *s, sljit_u32 n) { sh4::fpu_fsca(*s, n); }
void SLJIT_FUNC h_fipr(State *s, sljit_u32 n) { sh4::fpu_fipr(*s, n); }
void SLJIT_FUNC h_ftrv(State *s, sljit_u32 n) { sh4::fpu_ftrv(*s, n); }
void SLJIT_FUNC h_fmac(State *s, sljit_u32 n, sljit_u32 m) { sh4::fpu_fmac(*s, n, m); }
// frchg: the interpreter's own FPSCR write (the banks swapped, the cause field cleared, the host FP mode set)
void SLJIT_FUNC h_frchg(Cpu *c) { c->set_fpscr(c->s.fpscr ^ sh4::FPSCR_FR); }
// pref to the store-queue area: the queue's 32 bytes go out (as the interpreter's pref)
void SLJIT_FUNC h_sq(Cpu *c, sljit_u32 a) { c->bus->storeQueue(a, c->s.sq[(a >> 5) & 1]); }
// A wait loop's head (see Spin)
sljit_u32 SLJIT_FUNC h_spin(Rec *r, Spin *sp) { return r->spin(*sp) ? 1 : 0; }
// A store to a page with compiled code
void SLJIT_FUNC h_codew(Rec *r, sljit_u32 off, sljit_u32 len) { r->code_written(off, len); }

// ---- the code generator ----

using sh4::op_timing;
using sh4::CO;
using sh4::MT;

struct Gen
{
	sljit_compiler *C = nullptr;
	Rec &rec;
	Cpu &cpu;
	const u8 *ram;
	u32 mirror, lo, hi;
	const std::vector<u8> &is_code;
	const u8 *pages;
	std::vector<sljit_label *> lab;
	std::vector<std::pair<sljit_jump *, u32>> to_label;
	std::vector<sljit_jump *> to_exit, to_dispatch;
	struct Stub { sljit_jump *from; u32 pc; };   // end of the slice (or stale code): PC = pc, then out
	std::vector<Stub> stubs;
	size_t natives = 0;

	static constexpr sljit_sw o_r = offsetof(State, r), o_pc = offsetof(State, pc), o_cc = offsetof(State, cycle_counter),
		o_t = offsetof(State, t), o_gbr = offsetof(State, gbr), o_pr = offsetof(State, pr),
		o_mach = offsetof(State, mach), o_macl = offsetof(State, macl), o_lu = offsetof(State, last_unit),
		o_mo = offsetof(State, mem_ops), o_ins = offsetof(State, instructions), o_fr = offsetof(State, fr),
		o_xf = offsetof(State, xf), o_fpul = offsetof(State, fpul), o_fpscr = offsetof(State, fpscr),
		o_sr = offsetof(State, sr), o_sq = offsetof(State, sq);
	static sljit_sw FR(int n) { return o_fr + 4 * n; }
	// SZ=1 pair r (bit 0 picks XD): its low word (at the lower address) and high word
	static sljit_sw PAIR(int r) { return ((r & 1) ? o_xf : o_fr) + 8 * (r >> 1); }
	static sljit_sw R(int n) { return o_r + 4 * n; }

	Gen(Rec &r, Cpu &c, const u8 *ram, u32 mirror, u32 lo, u32 hi, const std::vector<u8> &is_code, const u8 *pages)
		: rec(r), cpu(c), ram(ram), mirror(mirror), lo(lo), hi(hi), is_code(is_code), pages(pages) {}

	bool compiled(u32 off) const { return off >= lo && off < hi && !(off & 1) && is_code[(off - lo) >> 1]; }
	void call(sljit_s32 types, void *fn) { sljit_emit_icall(C, SLJIT_CALL, types, SLJIT_IMM, SLJIT_FUNC_ADDR(fn)); }
	static sljit_sw imm(u32 v) { return (sljit_sw)(int32_t)v; }

	// The counters every instruction touches live in saved registers while the native code runs: the cycles left
	// in the slice (CC), the last instruction's unit (LU), the memory-instruction count (MO) and the instructions
	// run since the last flush (IC). flush() writes them to the state before anything that may look at it (the
	// interpreter's handler, the bus, the wait-loop check, leaving); reload() reads them back after.
	// A host with fewer than 8 saved registers (x86-64 but Windows': 6) keeps MO and IC in the state instead: the
	// memory-instruction count at its own place (o_mo), the instructions counted straight into o_ins (so flush and
	// reload leave both alone). The same counts either way.
	static constexpr bool COUNTERS_IN_REGS = SLJIT_NUMBER_OF_SAVED_REGISTERS >= 8;
	static constexpr sljit_s32 SAVEDS = COUNTERS_IN_REGS ? 8 : 6;
	static constexpr sljit_s32 CC = SLJIT_S4, LU = SLJIT_S5, IC = SLJIT_S(6), MO = SLJIT_S(7);
	sljit_s32 mo_r() const { return COUNTERS_IN_REGS ? MO : SLJIT_MEM1(SLJIT_S0); }
	sljit_sw mo_w() const { return COUNTERS_IN_REGS ? 0 : o_mo; }
	void flush()
	{
		sljit_emit_op1(C, SLJIT_MOV32, SLJIT_MEM1(SLJIT_S0), o_cc, CC, 0);
		sljit_emit_op1(C, SLJIT_MOV32, SLJIT_MEM1(SLJIT_S0), o_lu, LU, 0);
		if (!COUNTERS_IN_REGS) return;
		sljit_emit_op1(C, SLJIT_MOV32, SLJIT_MEM1(SLJIT_S0), o_mo, MO, 0);
		sljit_emit_op2(C, SLJIT_ADD, SLJIT_MEM1(SLJIT_S0), o_ins, SLJIT_MEM1(SLJIT_S0), o_ins, IC, 0);
		sljit_emit_op1(C, SLJIT_MOV, IC, 0, SLJIT_IMM, 0);
	}
	void reload()
	{
		sljit_emit_op1(C, SLJIT_MOV_S32, CC, 0, SLJIT_MEM1(SLJIT_S0), o_cc);
		sljit_emit_op1(C, SLJIT_MOV_S32, LU, 0, SLJIT_MEM1(SLJIT_S0), o_lu);
		if (COUNTERS_IN_REGS) sljit_emit_op1(C, SLJIT_MOV_S32, MO, 0, SLJIT_MEM1(SLJIT_S0), o_mo);
	}

	// state access (32-bit)
	void ld(sljit_s32 r, sljit_sw off) { sljit_emit_op1(C, SLJIT_MOV_U32, r, 0, SLJIT_MEM1(SLJIT_S0), off); }
	void st(sljit_sw off, sljit_s32 r) { sljit_emit_op1(C, SLJIT_MOV32, SLJIT_MEM1(SLJIT_S0), off, r, 0); }
	void sti(sljit_sw off, u32 v) { sljit_emit_op1(C, SLJIT_MOV32, SLJIT_MEM1(SLJIT_S0), off, SLJIT_IMM, imm(v)); }
	void op2(sljit_s32 op, sljit_s32 d, sljit_s32 a, sljit_s32 b) { sljit_emit_op2(C, op, d, 0, a, 0, b, 0); }
	void op2i(sljit_s32 op, sljit_s32 d, sljit_s32 a, u32 v) { sljit_emit_op2(C, op, d, 0, a, 0, SLJIT_IMM, imm(v)); }
	// T = the flag (condition) of the last flag-setting op
	void set_t(sljit_s32 cond) { sljit_emit_op_flags(C, SLJIT_MOV32, SLJIT_MEM1(SLJIT_S0), o_t, cond); }

	// ---- timing: the interpreter's Cpu::cost, inline, for the instruction op ----
	void timing(u16 op)
	{
		const auto &t = op_timing[op];
		if (t.memop)
		{
			// count before the increment, signed: the first three (and every one while the count is negative) cost 2 more
			sljit_jump *no = sljit_emit_cmp(C, SLJIT_SIG_GREATER_EQUAL | SLJIT_32, mo_r(), mo_w(), SLJIT_IMM, 3);
			op2i(SLJIT_SUB32, CC, CC, 2);
			sljit_set_label(no, sljit_emit_label(C));
			sljit_emit_op2(C, SLJIT_ADD32, mo_r(), mo_w(), mo_r(), mo_w(), SLJIT_IMM, 1);
		}
		if (t.unit == CO)
		{
			sljit_emit_op1(C, SLJIT_MOV32, LU, 0, SLJIT_IMM, CO);
			if (t.issue) op2i(SLJIT_SUB32, CC, CC, t.issue);
		}
		else
		{
			sljit_jump *p1 = sljit_emit_cmp(C, SLJIT_EQUAL | SLJIT_32, LU, 0, SLJIT_IMM, CO);
			sljit_jump *p2 = t.unit != MT ? sljit_emit_cmp(C, SLJIT_EQUAL | SLJIT_32, LU, 0, SLJIT_IMM, t.unit) : nullptr;
			sljit_emit_op1(C, SLJIT_MOV32, LU, 0, SLJIT_IMM, CO);   // paired: free, and the next can't pair
			sljit_jump *done = sljit_emit_jump(C, SLJIT_JUMP);
			sljit_label *paid = sljit_emit_label(C);
			sljit_set_label(p1, paid);
			if (p2) sljit_set_label(p2, paid);
			sljit_emit_op1(C, SLJIT_MOV32, LU, 0, SLJIT_IMM, t.unit);
			if (t.issue) op2i(SLJIT_SUB32, CC, CC, t.issue);
			sljit_set_label(done, sljit_emit_label(C));
		}
		if (COUNTERS_IN_REGS) sljit_emit_op2(C, SLJIT_ADD, IC, 0, IC, 0, SLJIT_IMM, 1);
		else sljit_emit_op2(C, SLJIT_ADD, SLJIT_MEM1(SLJIT_S0), o_ins, SLJIT_MEM1(SLJIT_S0), o_ins, SLJIT_IMM, 1);
	}

	// ---- flow ----

	// After an instruction whose flow is known: the end of the slice, then on to next (at RAM offset)
	void tail(u32 next, bool next_follows, bool stored = false)
	{
		stubs.push_back({sljit_emit_cmp(C, SLJIT_SIG_LESS_EQUAL | SLJIT_32, CC, 0, SLJIT_IMM, 0), mirror | next});
		if (stored)
		{
			// a store hit compiled code: the code may now be stale
			sljit_emit_op1(C, SLJIT_MOV, SLJIT_R0, 0, SLJIT_MEM0(), (sljit_sw)&rec.mismatch_count());
			stubs.push_back({sljit_emit_cmp(C, SLJIT_NOT_EQUAL, SLJIT_R0, 0, SLJIT_IMM, 0), mirror | next});
		}
		if (next_follows && compiled(next))
			return;
		if (compiled(next)) to_label.push_back({sljit_emit_jump(C, SLJIT_JUMP), next});
		else { sti(o_pc, mirror | next); to_exit.push_back(sljit_emit_jump(C, SLJIT_JUMP)); }
	}

	// After a branch to the address in S2: PC = S2, the end of the slice, then through the dispatcher
	void tail_indirect()
	{
		st(o_pc, SLJIT_S2);
		to_exit.push_back(sljit_emit_cmp(C, SLJIT_SIG_LESS_EQUAL | SLJIT_32, CC, 0, SLJIT_IMM, 0));
		to_dispatch.push_back(sljit_emit_jump(C, SLJIT_JUMP));
	}

	// After the interpreter's handler: it set PC and counted the cycles; the end of the slice, then on
	void tail_dynamic(u32 off, bool next_follows)
	{
		const u32 pc = mirror | off;
		to_exit.push_back(sljit_emit_cmp(C, SLJIT_SIG_LESS_EQUAL | SLJIT_32, CC, 0, SLJIT_IMM, 0));
		ld(SLJIT_R0, o_pc);
		to_dispatch.push_back(sljit_emit_cmp(C, SLJIT_NOT_EQUAL | SLJIT_32, SLJIT_R0, 0, SLJIT_IMM, imm(pc + 2)));
		if (next_follows && compiled(off + 2))
			return;
		if (compiled(off + 2)) to_label.push_back({sljit_emit_jump(C, SLJIT_JUMP), off + 2});
		else to_exit.push_back(sljit_emit_jump(C, SLJIT_JUMP));
	}

	// The interpreter's handler for the instruction (its effect, cycles and exceptions)
	void helper(u32 off, u16 op, bool next_follows)
	{
		sljit_emit_op1(C, SLJIT_MOV, SLJIT_R0, 0, SLJIT_IMM, (sljit_sw)&cpu);
		sljit_emit_op1(C, SLJIT_MOV32, SLJIT_R1, 0, SLJIT_IMM, imm(mirror | off));
		sljit_emit_op1(C, SLJIT_MOV32, SLJIT_R2, 0, SLJIT_IMM, op);
		flush();
		call(SLJIT_ARGS3V(P, 32, 32), (void *)h_step);
		reload();
		tail_dynamic(off, next_follows);
	}

	// ---- memory: the RAM fast path, else the bus (as the interpreter's rd/wr) ----

	// R0 = the value at the address in R0 (size 1, 2 or 4 bytes; sign-extended if sx)
	void mem_read(int size, bool sx)
	{
		op2i(SLJIT_LSHR32, SLJIT_R1, SLJIT_R0, 24);
		sljit_jump *s1 = sljit_emit_cmp(C, SLJIT_GREATER_EQUAL | SLJIT_32, SLJIT_R1, 0, SLJIT_IMM, 0xE0);
		op2i(SLJIT_AND32, SLJIT_R1, SLJIT_R1, 0x1C);
		sljit_jump *s2 = sljit_emit_cmp(C, SLJIT_NOT_EQUAL | SLJIT_32, SLJIT_R1, 0, SLJIT_IMM, 0x0C);
		sljit_emit_op2(C, SLJIT_AND, SLJIT_R1, 0, SLJIT_R0, 0, SLJIT_IMM, 0x1FFFFFF);
		const sljit_s32 mv = size == 1 ? (sx ? SLJIT_MOV_S8 : SLJIT_MOV_U8) : size == 2 ? (sx ? SLJIT_MOV_S16 : SLJIT_MOV_U16) : SLJIT_MOV_U32;
		sljit_emit_op1(C, mv, SLJIT_R0, 0, SLJIT_MEM2(SLJIT_S1, SLJIT_R1), 0);
		sljit_jump *done = sljit_emit_jump(C, SLJIT_JUMP);
		sljit_label *slow = sljit_emit_label(C);
		sljit_set_label(s1, slow);
		sljit_set_label(s2, slow);
		// the store queues (0xE0-0xE3): from the CPU's queue, as the board does
		op2i(SLJIT_LSHR32, SLJIT_R1, SLJIT_R0, 24);
		op2i(SLJIT_SUB32, SLJIT_R1, SLJIT_R1, 0xE0);
		sljit_jump *not_sq = sljit_emit_cmp(C, SLJIT_GREATER_EQUAL | SLJIT_32, SLJIT_R1, 0, SLJIT_IMM, 4);
		sljit_emit_op2(C, SLJIT_AND, SLJIT_R1, 0, SLJIT_R0, 0, SLJIT_IMM, 63 & ~(size - 1));
		sljit_emit_op2(C, SLJIT_ADD, SLJIT_R1, 0, SLJIT_R1, 0, SLJIT_IMM, o_sq);
		sljit_emit_op1(C, mv, SLJIT_R0, 0, SLJIT_MEM2(SLJIT_S0, SLJIT_R1), 0);
		sljit_jump *done2 = sljit_emit_jump(C, SLJIT_JUMP);
		sljit_set_label(not_sq, sljit_emit_label(C));
		sljit_emit_op1(C, SLJIT_MOV32, SLJIT_R1, 0, SLJIT_R0, 0);
		sljit_emit_op1(C, SLJIT_MOV, SLJIT_R0, 0, SLJIT_IMM, (sljit_sw)&cpu);
		flush();
		call(SLJIT_ARGS2(32, P, 32), size == 1 ? (void *)h_r8 : size == 2 ? (void *)h_r16 : (void *)h_r32);
		reload();
		if (sx && size < 4)
			sljit_emit_op1(C, size == 1 ? SLJIT_MOV_S8 : SLJIT_MOV_S16, SLJIT_R0, 0, SLJIT_R0, 0);
		sljit_label *end = sljit_emit_label(C);
		sljit_set_label(done, end);
		sljit_set_label(done2, end);
	}

	// Writes R2 (size bytes) to the address in R0
	void mem_write(int size)
	{
		op2i(SLJIT_LSHR32, SLJIT_R1, SLJIT_R0, 24);
		sljit_jump *s1 = sljit_emit_cmp(C, SLJIT_GREATER_EQUAL | SLJIT_32, SLJIT_R1, 0, SLJIT_IMM, 0xE0);
		op2i(SLJIT_AND32, SLJIT_R1, SLJIT_R1, 0x1C);
		sljit_jump *s2 = sljit_emit_cmp(C, SLJIT_NOT_EQUAL | SLJIT_32, SLJIT_R1, 0, SLJIT_IMM, 0x0C);
		sljit_emit_op2(C, SLJIT_AND, SLJIT_R1, 0, SLJIT_R0, 0, SLJIT_IMM, 0x1FFFFFF);
		const sljit_s32 mv = size == 1 ? SLJIT_MOV_U8 : size == 2 ? SLJIT_MOV_U16 : SLJIT_MOV32;
		sljit_emit_op1(C, mv, SLJIT_MEM2(SLJIT_S1, SLJIT_R1), 0, SLJIT_R2, 0);
		// a page with compiled code: tell the recompiler
		sljit_emit_op2(C, SLJIT_LSHR, SLJIT_R3, 0, SLJIT_R1, 0, SLJIT_IMM, 12);
		sljit_emit_op1(C, SLJIT_MOV, SLJIT_R2, 0, SLJIT_IMM, (sljit_sw)pages);
		sljit_emit_op1(C, SLJIT_MOV_U8, SLJIT_R3, 0, SLJIT_MEM2(SLJIT_R2, SLJIT_R3), 0);
		sljit_jump *clean = sljit_emit_cmp(C, SLJIT_EQUAL, SLJIT_R3, 0, SLJIT_IMM, 0);
		sljit_emit_op1(C, SLJIT_MOV, SLJIT_R0, 0, SLJIT_IMM, (sljit_sw)&rec);
		sljit_emit_op1(C, SLJIT_MOV32, SLJIT_R2, 0, SLJIT_IMM, size);
		flush();
		call(SLJIT_ARGS3V(P, 32, 32), (void *)h_codew);
		reload();
		sljit_jump *done1 = sljit_emit_jump(C, SLJIT_JUMP);
		sljit_label *slow = sljit_emit_label(C);
		sljit_set_label(s1, slow);
		sljit_set_label(s2, slow);
		// the Elan RAM (pages 0x0A-0x0B of each block below 0xE0, as Board::write): the bytes and the 4 KB page's
		// save-state generation, inline (the game's command lists: about 50,000 stores a field)
		sljit_jump *not_e1 = nullptr, *not_e2 = nullptr, *done_e = nullptr;
		if (cpu.eram && cpu.eram_gen && cpu.eram_gen_now)
		{
			op2i(SLJIT_LSHR32, SLJIT_R1, SLJIT_R0, 24);
			not_e1 = sljit_emit_cmp(C, SLJIT_GREATER_EQUAL | SLJIT_32, SLJIT_R1, 0, SLJIT_IMM, 0xE0);
			op2i(SLJIT_AND32, SLJIT_R1, SLJIT_R1, 0x1E);
			not_e2 = sljit_emit_cmp(C, SLJIT_NOT_EQUAL | SLJIT_32, SLJIT_R1, 0, SLJIT_IMM, 0x0A);
			sljit_emit_op2(C, SLJIT_AND, SLJIT_R1, 0, SLJIT_R0, 0, SLJIT_IMM, 0x1FFFFFF);
			sljit_emit_op1(C, SLJIT_MOV, SLJIT_R3, 0, SLJIT_IMM, (sljit_sw)cpu.eram);
			sljit_emit_op1(C, mv, SLJIT_MEM2(SLJIT_R3, SLJIT_R1), 0, SLJIT_R2, 0);
			sljit_emit_op2(C, SLJIT_LSHR, SLJIT_R1, 0, SLJIT_R1, 0, SLJIT_IMM, 12);
			sljit_emit_op1(C, SLJIT_MOV, SLJIT_R3, 0, SLJIT_IMM, (sljit_sw)&cpu.eram_gen_now);
			sljit_emit_op1(C, SLJIT_MOV, SLJIT_R3, 0, SLJIT_MEM1(SLJIT_R3), 0);
			sljit_emit_op1(C, SLJIT_MOV_U32, SLJIT_R2, 0, SLJIT_MEM1(SLJIT_R3), 0);
			sljit_emit_op1(C, SLJIT_MOV, SLJIT_R3, 0, SLJIT_IMM, (sljit_sw)&cpu.eram_gen);
			sljit_emit_op1(C, SLJIT_MOV, SLJIT_R3, 0, SLJIT_MEM1(SLJIT_R3), 0);
			sljit_emit_op1(C, SLJIT_MOV32, SLJIT_MEM2(SLJIT_R3, SLJIT_R1), 2, SLJIT_R2, 0);
			done_e = sljit_emit_jump(C, SLJIT_JUMP);
			sljit_label *not_e = sljit_emit_label(C);
			sljit_set_label(not_e1, not_e);
			sljit_set_label(not_e2, not_e);
		}
		// the store queues (0xE0-0xE3): into the CPU's queue, as the board does
		op2i(SLJIT_LSHR32, SLJIT_R1, SLJIT_R0, 24);
		op2i(SLJIT_SUB32, SLJIT_R1, SLJIT_R1, 0xE0);
		sljit_jump *not_sq = sljit_emit_cmp(C, SLJIT_GREATER_EQUAL | SLJIT_32, SLJIT_R1, 0, SLJIT_IMM, 4);
		sljit_emit_op2(C, SLJIT_AND, SLJIT_R1, 0, SLJIT_R0, 0, SLJIT_IMM, 63 & ~(size - 1));
		sljit_emit_op2(C, SLJIT_ADD, SLJIT_R1, 0, SLJIT_R1, 0, SLJIT_IMM, o_sq);
		sljit_emit_op1(C, mv, SLJIT_MEM2(SLJIT_S0, SLJIT_R1), 0, SLJIT_R2, 0);
		sljit_jump *done2 = sljit_emit_jump(C, SLJIT_JUMP);
		sljit_set_label(not_sq, sljit_emit_label(C));
		sljit_emit_op1(C, SLJIT_MOV32, SLJIT_R1, 0, SLJIT_R0, 0);
		sljit_emit_op1(C, SLJIT_MOV, SLJIT_R0, 0, SLJIT_IMM, (sljit_sw)&cpu);
		flush();
		call(SLJIT_ARGS3V(P, 32, 32), size == 1 ? (void *)h_w8 : size == 2 ? (void *)h_w16 : (void *)h_w32);
		reload();
		sljit_label *done = sljit_emit_label(C);
		sljit_set_label(clean, done);
		sljit_set_label(done1, done);
		sljit_set_label(done2, done);
		if (done_e) sljit_set_label(done_e, done);
	}

	// ---- the native forms ----

	static int n_of(u16 op) { return (op >> 8) & 15; }
	static int m_of(u16 op) { return (op >> 4) & 15; }
	static s32 simm8(u16 op) { return (s32)(int8_t)(op & 0xFF); }

	// Can op be done natively (body only: no flow; for delay slots too)? Must match body().
	static bool simple(u16 op)
	{
		switch (op >> 12)
		{
		case 0x0:
			switch (op & 0xF)
			{
			case 0x4: case 0x5: case 0x6: case 0x7: case 0xC: case 0xD: case 0xE: return true;
			case 0x3: return ((op >> 4) & 0xF) == 0x8;   // pref
			case 0x8: return op == 0x0008 || op == 0x0018;
			case 0x9: return op == 0x0009 || (op & 0xFF) == 0x29;
			case 0xA: return ((op >> 4) & 0xF) <= 2;   // sts mach, macl, pr
			}
			return false;
		case 0x1: return true;
		case 0x2: return (op & 0xF) != 0x3 && (op & 0xF) != 0x7 && (op & 0xF) != 0xC && (op & 0xF) != 0xD;
		case 0x3:
			switch (op & 0xF)
			{
			case 0x0: case 0x2: case 0x3: case 0x6: case 0x7: case 0x8: case 0xA: case 0xC: case 0xE: return true;
			}
			return false;
		case 0x4:
			switch (op & 0xFF)
			{
			case 0x00: case 0x01: case 0x10: case 0x11: case 0x15: case 0x20: case 0x21: case 0x08: case 0x18:
			case 0x28: case 0x09: case 0x19: case 0x29: case 0x22: case 0x26: case 0x2A: case 0x0A: case 0x1A:
			case 0x12: case 0x02: case 0x16: case 0x06:
				return true;
			}
			return (op & 0xF) == 0xC || (op & 0xF) == 0xD;   // shad, shld
		case 0x5: return true;
		case 0x6: return (op & 0xF) != 0x8;
		case 0x7: return true;
		case 0x8:
			switch ((op >> 8) & 0xF)
			{
			case 0x0: case 0x1: case 0x4: case 0x5: case 0x8: return true;
			}
			return false;
		case 0x9: return true;
		case 0xC:
			switch ((op >> 8) & 0xF)
			{
			case 0x0: case 0x1: case 0x2: case 0x4: case 0x5: case 0x6: case 0x7: case 0x8: case 0x9: case 0xA:
			case 0xB:
				return true;
			}
			return false;
		case 0xD: case 0xE: return true;
		}
		return false;
	}

	// R0 = Rn op Rm style helpers
	void rr(sljit_s32 o, int n, int m) { ld(SLJIT_R0, R(n)); ld(SLJIT_R1, R(m)); op2(o, SLJIT_R0, SLJIT_R0, SLJIT_R1); st(R(n), SLJIT_R0); }
	void cmp_rr(int n, int m, sljit_s32 set, sljit_s32 cond)
	{
		ld(SLJIT_R0, R(n)); ld(SLJIT_R1, R(m));
		sljit_emit_op2u(C, SLJIT_SUB32 | set, SLJIT_R0, 0, SLJIT_R1, 0);
		set_t(cond);
	}
	// store R2 to Rn - size, then Rn = that address
	void pre_dec_store(int n, int size)
	{
		ld(SLJIT_R0, R(n));
		op2i(SLJIT_SUB32, SLJIT_R0, SLJIT_R0, size);
		sljit_emit_op1(C, SLJIT_MOV32, SLJIT_S3, 0, SLJIT_R0, 0);   // (S2 may hold a branch's target)
		mem_write(size);
		st(R(n), SLJIT_S3);
	}

	// The instruction's effect (the forms simple() accepts), at RAM offset off; returns whether it stores
	bool body(u32 off, u16 op)
	{
		const int n = n_of(op), m = m_of(op);
		const u32 pc = mirror | off;
		switch (op >> 12)
		{
		case 0x0:
			switch (op & 0xF)
			{
			case 0x4: case 0x5: case 0x6:   // mov.x Rm,@(R0,Rn)
			{
				const int size = (op & 0xF) == 4 ? 1 : (op & 0xF) == 5 ? 2 : 4;
				ld(SLJIT_R0, R(0)); ld(SLJIT_R1, R(n)); op2(SLJIT_ADD32, SLJIT_R0, SLJIT_R0, SLJIT_R1);
				ld(SLJIT_R2, R(m));
				mem_write(size);
				return true;
			}
			case 0x7:   // mul.l
				ld(SLJIT_R0, R(n)); ld(SLJIT_R1, R(m)); op2(SLJIT_MUL32, SLJIT_R0, SLJIT_R0, SLJIT_R1); st(o_macl, SLJIT_R0);
				return false;
			case 0xC: case 0xD: case 0xE:   // mov.x @(R0,Rm),Rn
			{
				const int size = (op & 0xF) == 0xC ? 1 : (op & 0xF) == 0xD ? 2 : 4;
				ld(SLJIT_R0, R(0)); ld(SLJIT_R1, R(m)); op2(SLJIT_ADD32, SLJIT_R0, SLJIT_R0, SLJIT_R1);
				mem_read(size, true);
				st(R(n), SLJIT_R0);
				return false;
			}
			case 0x3:   // pref: a store-queue address sends the queue
			{
				ld(SLJIT_R1, R(n));
				op2i(SLJIT_LSHR32, SLJIT_R0, SLJIT_R1, 26);
				sljit_jump *no = sljit_emit_cmp(C, SLJIT_NOT_EQUAL | SLJIT_32, SLJIT_R0, 0, SLJIT_IMM, 0x38);
				sljit_emit_op1(C, SLJIT_MOV, SLJIT_R0, 0, SLJIT_IMM, (sljit_sw)&cpu);
				flush();
				call(SLJIT_ARGS2V(P, 32), (void *)h_sq);
				reload();
				sljit_set_label(no, sljit_emit_label(C));
				return false;
			}
			case 0x8: sti(o_t, op == 0x0018 ? 1 : 0); return false;   // clrt, sett
			case 0x9:
				if (op != 0x0009) { ld(SLJIT_R0, o_t); st(R(n), SLJIT_R0); }   // movt
				return false;
			case 0xA:   // sts mach/macl/pr,Rn
				ld(SLJIT_R0, m == 0 ? o_mach : m == 1 ? o_macl : o_pr); st(R(n), SLJIT_R0);
				return false;
			}
			break;
		case 0x1:   // mov.l Rm,@(disp,Rn)
			ld(SLJIT_R0, R(n)); op2i(SLJIT_ADD32, SLJIT_R0, SLJIT_R0, (op & 0xF) * 4); ld(SLJIT_R2, R(m));
			mem_write(4);
			return true;
		case 0x2:
			switch (op & 0xF)
			{
			case 0x0: case 0x1: case 0x2:   // mov.x Rm,@Rn
				ld(SLJIT_R0, R(n)); ld(SLJIT_R2, R(m));
				mem_write((op & 0xF) == 0 ? 1 : (op & 0xF) == 1 ? 2 : 4);
				return true;
			case 0x4: case 0x5: case 0x6:   // mov.x Rm,@-Rn
				ld(SLJIT_R2, R(m));
				pre_dec_store(n, (op & 0xF) == 4 ? 1 : (op & 0xF) == 5 ? 2 : 4);
				return true;
			case 0x8:   // tst Rm,Rn
				ld(SLJIT_R0, R(n)); ld(SLJIT_R1, R(m));
				sljit_emit_op2u(C, SLJIT_AND32 | SLJIT_SET_Z, SLJIT_R0, 0, SLJIT_R1, 0);
				set_t(SLJIT_ZERO);
				return false;
			case 0x9: rr(SLJIT_AND32, n, m); return false;
			case 0xA: rr(SLJIT_XOR32, n, m); return false;
			case 0xB: rr(SLJIT_OR32, n, m); return false;
			case 0xE:   // mulu.w
				ld(SLJIT_R0, R(n)); ld(SLJIT_R1, R(m));
				sljit_emit_op1(C, SLJIT_MOV32_U16, SLJIT_R0, 0, SLJIT_R0, 0);
				sljit_emit_op1(C, SLJIT_MOV32_U16, SLJIT_R1, 0, SLJIT_R1, 0);
				op2(SLJIT_MUL32, SLJIT_R0, SLJIT_R0, SLJIT_R1); st(o_macl, SLJIT_R0);
				return false;
			case 0xF:   // muls.w
				ld(SLJIT_R0, R(n)); ld(SLJIT_R1, R(m));
				sljit_emit_op1(C, SLJIT_MOV32_S16, SLJIT_R0, 0, SLJIT_R0, 0);
				sljit_emit_op1(C, SLJIT_MOV32_S16, SLJIT_R1, 0, SLJIT_R1, 0);
				op2(SLJIT_MUL32, SLJIT_R0, SLJIT_R0, SLJIT_R1); st(o_macl, SLJIT_R0);
				return false;
			}
			break;
		case 0x3:
			switch (op & 0xF)
			{
			case 0x0: cmp_rr(n, m, SLJIT_SET_Z, SLJIT_EQUAL); return false;                       // cmp/eq
			case 0x2: cmp_rr(n, m, SLJIT_SET_GREATER_EQUAL, SLJIT_GREATER_EQUAL); return false;    // cmp/hs
			case 0x3: cmp_rr(n, m, SLJIT_SET_SIG_GREATER_EQUAL, SLJIT_SIG_GREATER_EQUAL); return false;   // cmp/ge
			case 0x6: cmp_rr(n, m, SLJIT_SET_GREATER, SLJIT_GREATER); return false;                // cmp/hi
			case 0x7: cmp_rr(n, m, SLJIT_SET_SIG_GREATER, SLJIT_SIG_GREATER); return false;        // cmp/gt
			case 0x8: rr(SLJIT_SUB32, n, m); return false;
			case 0xC: rr(SLJIT_ADD32, n, m); return false;
			case 0xA: carry(n, m, SLJIT_SUB); return false;   // subc
			case 0xE: carry(n, m, SLJIT_ADD); return false;   // addc
			}
			break;
		case 0x4:
			switch (op & 0xFF)
			{
			case 0x00: case 0x20:   // shll, shal
				ld(SLJIT_R0, R(n)); op2i(SLJIT_LSHR32, SLJIT_R1, SLJIT_R0, 31); st(o_t, SLJIT_R1);
				op2i(SLJIT_SHL32, SLJIT_R0, SLJIT_R0, 1); st(R(n), SLJIT_R0);
				return false;
			case 0x01:   // shlr
				ld(SLJIT_R0, R(n)); op2i(SLJIT_AND32, SLJIT_R1, SLJIT_R0, 1); st(o_t, SLJIT_R1);
				op2i(SLJIT_LSHR32, SLJIT_R0, SLJIT_R0, 1); st(R(n), SLJIT_R0);
				return false;
			case 0x21:   // shar
				ld(SLJIT_R0, R(n)); op2i(SLJIT_AND32, SLJIT_R1, SLJIT_R0, 1); st(o_t, SLJIT_R1);
				op2i(SLJIT_ASHR32, SLJIT_R0, SLJIT_R0, 1); st(R(n), SLJIT_R0);
				return false;
			case 0x10:   // dt
				ld(SLJIT_R0, R(n));
				sljit_emit_op2(C, SLJIT_SUB32 | SLJIT_SET_Z, SLJIT_R0, 0, SLJIT_R0, 0, SLJIT_IMM, 1);
				st(R(n), SLJIT_R0);
				set_t(SLJIT_ZERO);
				return false;
			case 0x11:   // cmp/pz
				ld(SLJIT_R0, R(n));
				sljit_emit_op2u(C, SLJIT_SUB32 | SLJIT_SET_SIG_GREATER_EQUAL, SLJIT_R0, 0, SLJIT_IMM, 0);
				set_t(SLJIT_SIG_GREATER_EQUAL);
				return false;
			case 0x15:   // cmp/pl
				ld(SLJIT_R0, R(n));
				sljit_emit_op2u(C, SLJIT_SUB32 | SLJIT_SET_SIG_GREATER, SLJIT_R0, 0, SLJIT_IMM, 0);
				set_t(SLJIT_SIG_GREATER);
				return false;
			case 0x08: case 0x18: case 0x28:   // shll2/8/16
				ld(SLJIT_R0, R(n)); op2i(SLJIT_SHL32, SLJIT_R0, SLJIT_R0, (op & 0xF0) == 0 ? 2 : (op & 0xF0) == 0x10 ? 8 : 16);
				st(R(n), SLJIT_R0);
				return false;
			case 0x09: case 0x19: case 0x29:   // shlr2/8/16
				ld(SLJIT_R0, R(n)); op2i(SLJIT_LSHR32, SLJIT_R0, SLJIT_R0, (op & 0xF0) == 0 ? 2 : (op & 0xF0) == 0x10 ? 8 : 16);
				st(R(n), SLJIT_R0);
				return false;
			case 0x22: case 0x12: case 0x02:   // sts.l pr/macl/mach,@-Rn
				ld(SLJIT_R2, (op & 0xF0) == 0x20 ? o_pr : (op & 0xF0) == 0x10 ? o_macl : o_mach);
				pre_dec_store(n, 4);
				return true;
			case 0x26: case 0x16: case 0x06:   // lds.l @Rn+,pr/macl/mach
				ld(SLJIT_R0, R(n));
				mem_read(4, false);
				st((op & 0xF0) == 0x20 ? o_pr : (op & 0xF0) == 0x10 ? o_macl : o_mach, SLJIT_R0);
				ld(SLJIT_R0, R(n)); op2i(SLJIT_ADD32, SLJIT_R0, SLJIT_R0, 4); st(R(n), SLJIT_R0);
				return false;
			case 0x2A: case 0x1A: case 0x0A:   // lds Rn,pr/macl/mach
				ld(SLJIT_R0, R(n)); st((op & 0xF0) == 0x20 ? o_pr : (op & 0xF0) == 0x10 ? o_macl : o_mach, SLJIT_R0);
				return false;
			}
			if ((op & 0xF) == 0xC || (op & 0xF) == 0xD)   // shad, shld (as the interpreter: by Rm's low 5 bits, either way)
			{
				const bool arith = (op & 0xF) == 0xC;
				ld(SLJIT_R0, R(n)); ld(SLJIT_R1, R(m));
				sljit_jump *neg = sljit_emit_cmp(C, SLJIT_SIG_LESS | SLJIT_32, SLJIT_R1, 0, SLJIT_IMM, 0);
				op2i(SLJIT_AND32, SLJIT_R1, SLJIT_R1, 31);
				op2(SLJIT_SHL32, SLJIT_R0, SLJIT_R0, SLJIT_R1);
				sljit_jump *done1 = sljit_emit_jump(C, SLJIT_JUMP);
				sljit_set_label(neg, sljit_emit_label(C));
				op2i(SLJIT_AND32, SLJIT_R2, SLJIT_R1, 31);
				sljit_jump *zero = sljit_emit_cmp(C, SLJIT_EQUAL | SLJIT_32, SLJIT_R2, 0, SLJIT_IMM, 0);
				sljit_emit_op2(C, SLJIT_XOR32, SLJIT_R2, 0, SLJIT_R1, 0, SLJIT_IMM, -1);
				op2i(SLJIT_AND32, SLJIT_R2, SLJIT_R2, 31);
				op2i(SLJIT_ADD32, SLJIT_R2, SLJIT_R2, 1);
				op2(arith ? SLJIT_ASHR32 : SLJIT_LSHR32, SLJIT_R0, SLJIT_R0, SLJIT_R2);
				sljit_jump *done2 = sljit_emit_jump(C, SLJIT_JUMP);
				sljit_set_label(zero, sljit_emit_label(C));
				if (arith) op2i(SLJIT_ASHR32, SLJIT_R0, SLJIT_R0, 31);   // all sign bits
				else sljit_emit_op1(C, SLJIT_MOV32, SLJIT_R0, 0, SLJIT_IMM, 0);
				sljit_label *done = sljit_emit_label(C);
				sljit_set_label(done1, done);
				sljit_set_label(done2, done);
				st(R(n), SLJIT_R0);
				return false;
			}
			break;
		case 0x5:   // mov.l @(disp,Rm),Rn
			ld(SLJIT_R0, R(m)); op2i(SLJIT_ADD32, SLJIT_R0, SLJIT_R0, (op & 0xF) * 4);
			mem_read(4, false);
			st(R(n), SLJIT_R0);
			return false;
		case 0x6:
			switch (op & 0xF)
			{
			case 0x0: case 0x1: case 0x2:   // mov.x @Rm,Rn
				ld(SLJIT_R0, R(m));
				mem_read((op & 0xF) == 0 ? 1 : (op & 0xF) == 1 ? 2 : 4, true);
				st(R(n), SLJIT_R0);
				return false;
			case 0x4: case 0x5: case 0x6:   // mov.x @Rm+,Rn
			{
				const int size = (op & 0xF) == 4 ? 1 : (op & 0xF) == 5 ? 2 : 4;
				ld(SLJIT_R0, R(m));
				mem_read(size, true);
				if (n != m) { ld(SLJIT_R1, R(m)); op2i(SLJIT_ADD32, SLJIT_R1, SLJIT_R1, size); st(R(m), SLJIT_R1); }
				st(R(n), SLJIT_R0);
				return false;
			}
			case 0x3: ld(SLJIT_R0, R(m)); st(R(n), SLJIT_R0); return false;   // mov
			case 0x7: ld(SLJIT_R0, R(m)); sljit_emit_op2(C, SLJIT_XOR32, SLJIT_R0, 0, SLJIT_R0, 0, SLJIT_IMM, -1); st(R(n), SLJIT_R0); return false;
			case 0x9:   // swap.w
				ld(SLJIT_R0, R(m)); op2i(SLJIT_SHL32, SLJIT_R1, SLJIT_R0, 16); op2i(SLJIT_LSHR32, SLJIT_R0, SLJIT_R0, 16);
				op2(SLJIT_OR32, SLJIT_R0, SLJIT_R0, SLJIT_R1); st(R(n), SLJIT_R0);
				return false;
			case 0xA: carry(n, m, SLJIT_SUB, true); return false;   // negc
			case 0xB:   // neg
				ld(SLJIT_R1, R(m)); sljit_emit_op2(C, SLJIT_SUB32, SLJIT_R0, 0, SLJIT_IMM, 0, SLJIT_R1, 0); st(R(n), SLJIT_R0);
				return false;
			case 0xC: ld(SLJIT_R0, R(m)); sljit_emit_op1(C, SLJIT_MOV32_U8, SLJIT_R0, 0, SLJIT_R0, 0); st(R(n), SLJIT_R0); return false;
			case 0xD: ld(SLJIT_R0, R(m)); sljit_emit_op1(C, SLJIT_MOV32_U16, SLJIT_R0, 0, SLJIT_R0, 0); st(R(n), SLJIT_R0); return false;
			case 0xE: ld(SLJIT_R0, R(m)); sljit_emit_op1(C, SLJIT_MOV32_S8, SLJIT_R0, 0, SLJIT_R0, 0); st(R(n), SLJIT_R0); return false;
			case 0xF: ld(SLJIT_R0, R(m)); sljit_emit_op1(C, SLJIT_MOV32_S16, SLJIT_R0, 0, SLJIT_R0, 0); st(R(n), SLJIT_R0); return false;
			}
			break;
		case 0x7:   // add #imm,Rn
			ld(SLJIT_R0, R(n)); op2i(SLJIT_ADD32, SLJIT_R0, SLJIT_R0, (u32)simm8(op)); st(R(n), SLJIT_R0);
			return false;
		case 0x8:
			switch ((op >> 8) & 0xF)
			{
			case 0x0: case 0x1:   // mov.b/w R0,@(disp,Rm)
			{
				const int size = ((op >> 8) & 0xF) == 0 ? 1 : 2;
				ld(SLJIT_R0, R(m)); op2i(SLJIT_ADD32, SLJIT_R0, SLJIT_R0, (op & 0xF) * size); ld(SLJIT_R2, R(0));
				mem_write(size);
				return true;
			}
			case 0x4: case 0x5:   // mov.b/w @(disp,Rm),R0
			{
				const int size = ((op >> 8) & 0xF) == 4 ? 1 : 2;
				ld(SLJIT_R0, R(m)); op2i(SLJIT_ADD32, SLJIT_R0, SLJIT_R0, (op & 0xF) * size);
				mem_read(size, true);
				st(R(0), SLJIT_R0);
				return false;
			}
			case 0x8:   // cmp/eq #imm,R0
				ld(SLJIT_R0, R(0));
				sljit_emit_op2u(C, SLJIT_SUB32 | SLJIT_SET_Z, SLJIT_R0, 0, SLJIT_IMM, simm8(op));
				set_t(SLJIT_EQUAL);
				return false;
			}
			break;
		case 0x9:   // mov.w @(disp,PC),Rn
			sljit_emit_op1(C, SLJIT_MOV32, SLJIT_R0, 0, SLJIT_IMM, imm(pc + 4 + (op & 0xFF) * 2));
			mem_read(2, true);
			st(R(n), SLJIT_R0);
			return false;
		case 0xC:
		{
			const u32 d = op & 0xFF;
			switch ((op >> 8) & 0xF)
			{
			case 0x0: case 0x1: case 0x2:   // mov.x R0,@(disp,GBR)
			{
				const int size = 1 << ((op >> 8) & 3);
				ld(SLJIT_R0, o_gbr); op2i(SLJIT_ADD32, SLJIT_R0, SLJIT_R0, d * size); ld(SLJIT_R2, R(0));
				mem_write(size);
				return true;
			}
			case 0x4: case 0x5: case 0x6:   // mov.x @(disp,GBR),R0
			{
				const int size = 1 << ((op >> 8) & 3);
				ld(SLJIT_R0, o_gbr); op2i(SLJIT_ADD32, SLJIT_R0, SLJIT_R0, d * size);
				mem_read(size, true);
				st(R(0), SLJIT_R0);
				return false;
			}
			case 0x7: sti(R(0), ((pc + 4) & ~3u) + d * 4); return false;   // mova
			case 0x8:   // tst #imm,R0
				ld(SLJIT_R0, R(0));
				sljit_emit_op2u(C, SLJIT_AND32 | SLJIT_SET_Z, SLJIT_R0, 0, SLJIT_IMM, d);
				set_t(SLJIT_ZERO);
				return false;
			case 0x9: ld(SLJIT_R0, R(0)); op2i(SLJIT_AND32, SLJIT_R0, SLJIT_R0, d); st(R(0), SLJIT_R0); return false;
			case 0xA: ld(SLJIT_R0, R(0)); op2i(SLJIT_XOR32, SLJIT_R0, SLJIT_R0, d); st(R(0), SLJIT_R0); return false;
			case 0xB: ld(SLJIT_R0, R(0)); op2i(SLJIT_OR32, SLJIT_R0, SLJIT_R0, d); st(R(0), SLJIT_R0); return false;
			}
			break;
		}
		case 0xD:   // mov.l @(disp,PC),Rn
			sljit_emit_op1(C, SLJIT_MOV32, SLJIT_R0, 0, SLJIT_IMM, imm(((pc + 4) & ~3u) + (op & 0xFF) * 4));
			mem_read(4, false);
			st(R(n), SLJIT_R0);
			return false;
		case 0xE: sti(R(n), (u32)simm8(op)); return false;   // mov #imm,Rn
		}
		return false;
	}

	// A branch with a delay slot, done natively when the slot is simple: the target is worked out first (into S2
	// for indirect ones), then the slot runs with its timing, then the branch's timing (as the interpreter: the
	// slot's cost is counted inside the branch's), then PR, then on
	bool branch(u32 off, u16 op, bool next_follows)
	{
		const u32 pc = mirror | off;
		const int n = n_of(op);
		auto slot_op = [&] { return op_at(ram, off + 2); };
		// a slot natively: a simple form, or an FPU form (its guard checked before the branch: if it fails, the
		// whole branch goes to the handler; SZ forms take the SZ=0 form natively)
		auto slot_fp = [&] { return !nofp && fp_kind(slot_op()) != F_NO; };
		auto slot_ok = [&] { return compiled(off + 2) && !skipped(slot_op()) && (simple(slot_op()) || slot_fp()); };
		sljit_jump *guard = nullptr;
		auto slot_guard = [&] {
			if (!slot_fp()) return;
			const int k = fp_kind(slot_op());
			ld(SLJIT_R0, o_sr);
			op2i(SLJIT_AND32, SLJIT_R0, SLJIT_R0, sh4::SR_FD);
			ld(SLJIT_R1, o_fpscr);
			op2i(SLJIT_AND32, SLJIT_R1, SLJIT_R1, (k == F_FD_PR ? sh4::FPSCR_PR : 0) | (k == F_SZ ? sh4::FPSCR_SZ : 0));
			op2(SLJIT_OR32, SLJIT_R0, SLJIT_R0, SLJIT_R1);
			guard = sljit_emit_cmp(C, SLJIT_NOT_EQUAL | SLJIT_32, SLJIT_R0, 0, SLJIT_IMM, 0);
		};
		auto slot = [&] {
			u16 so = slot_op();
			bool w;
			if (slot_fp())
			{
				fbody(so, false);
				const u32 lo4 = so & 0xF;
				w = ((so >> 12) == 0x4 && ((so & 0xFF) == 0x52 || (so & 0xFF) == 0x62))
					|| ((so >> 12) == 0xF && (lo4 == 0x7 || lo4 == 0xA || lo4 == 0xB));
			}
			else
				w = body(off + 2, so);
			timing(so);
			return w;
		};
		auto unguard = [&] {
			if (!guard) return;
			sljit_set_label(guard, sljit_emit_label(C));
			helper(off, op, false);
		};
		const u32 top = op >> 12;
		if (top == 0x8 && ((op >> 8) & 0xD) == 0x9 && br_on('c'))   // bt, bf (no slot)
		{
			const bool on_t = ((op >> 8) & 0xF) == 0x9;
			ld(SLJIT_R0, o_t);
			sljit_jump *taken = sljit_emit_cmp(C, on_t ? SLJIT_NOT_EQUAL | SLJIT_32 : SLJIT_EQUAL | SLJIT_32, SLJIT_R0, 0, SLJIT_IMM, 0);
			timing(op);
			tail(off + 2, false);   // (the taken path's code comes next, so no falling through)
			sljit_set_label(taken, sljit_emit_label(C));
			timing(op);
			tail(off + 4 + (u32)(simm8(op) * 2), false);
			return true;
		}
		if (top == 0x8 && ((op >> 8) & 0xD) == 0xD && br_on('s'))   // bt/s, bf/s: the slot runs only when taken
		{
			if (!slot_ok()) return false;
			slot_guard();
			const bool on_t = ((op >> 8) & 0xF) == 0xD;
			ld(SLJIT_R0, o_t);
			sljit_jump *taken = sljit_emit_cmp(C, on_t ? SLJIT_NOT_EQUAL | SLJIT_32 : SLJIT_EQUAL | SLJIT_32, SLJIT_R0, 0, SLJIT_IMM, 0);
			timing(op);
			tail(off + 2, false);   // (the taken path's code comes next, so no falling through)
			sljit_set_label(taken, sljit_emit_label(C));
			bool w = slot();
			timing(op);
			tail(off + 4 + (u32)(simm8(op) * 2), false, w);
			unguard();
			return true;
		}
		if ((top == 0xA || top == 0xB) && br_on('a'))   // bra, bsr
		{
			if (!slot_ok()) return false;
			slot_guard();
			s32 d = op & 0xFFF;
			if (d & 0x800) d -= 0x1000;
			bool w = slot();
			timing(op);
			if (top == 0xB) sti(o_pr, pc + 4);
			tail(off + 4 + (u32)(d * 2), false, w);
			unguard();
			return true;
		}
		const bool rts = op == 0x000B, jsr = (op & 0xF0FF) == 0x400B, jmp = (op & 0xF0FF) == 0x402B,
			braf = (op & 0xF0FF) == 0x0023, bsrf = (op & 0xF0FF) == 0x0003;
		if ((rts || jsr || jmp || braf || bsrf) && br_on('i'))
		{
			if (!slot_ok()) return false;
			slot_guard();
			if (rts) ld(SLJIT_S2, o_pr);
			else if (jsr || jmp) ld(SLJIT_S2, R(n));
			else { ld(SLJIT_S2, R(n)); op2i(SLJIT_ADD32, SLJIT_S2, SLJIT_S2, pc + 4); }
			bool w = slot();
			timing(op);
			if (jsr || bsrf) sti(o_pr, pc + 4);
			if (w)
			{
				sljit_emit_op1(C, SLJIT_MOV, SLJIT_R0, 0, SLJIT_MEM0(), (sljit_sw)&rec.mismatch_count());
				sljit_jump *ok = sljit_emit_cmp(C, SLJIT_EQUAL, SLJIT_R0, 0, SLJIT_IMM, 0);
				st(o_pc, SLJIT_S2);
				to_exit.push_back(sljit_emit_jump(C, SLJIT_JUMP));
				sljit_set_label(ok, sljit_emit_label(C));
			}
			tail_indirect();
			unguard();
			return true;
		}
		return false;
	}

	const bool native_only = getenv("VF4_REC_HELPERS") == nullptr;   // VF4_REC_HELPERS=1: every instruction through the handler

	// ---- the FPU, natively (single precision) ----
	//
	// Every FPU instruction first checks SR.FD (FPU disabled: the handler raises the exception) and, where the
	// instruction depends on it, FPSCR.PR (double precision: the handler; VF4 never sets it); the moves pick their
	// SZ form at run time. The host's FP mode is the one the interpreter sets (Cpu::host_fp_mode), so host float
	// operations give the interpreter's bits; ftrc, fsqrt, fsca, fipr, ftrv and fmac call the interpreter's own
	// code (sh4.h).

	// subc, addc and negc (zero: from 0, not Rn): Rn = Rn op Rm op T in 64 bits on the zero-extended values, the
	// borrow or carry is bit 32 (the interpreter's two-step test gives the same: at most one step can wrap)
	void carry(int n, int m, sljit_s32 o, bool zero = false)
	{
		if (!zero) ld(SLJIT_R0, R(n)); else sljit_emit_op1(C, SLJIT_MOV, SLJIT_R0, 0, SLJIT_IMM, 0);
		ld(SLJIT_R1, R(m)); ld(SLJIT_R2, o_t);
		op2(o, SLJIT_R0, SLJIT_R0, SLJIT_R1);
		op2(o, SLJIT_R0, SLJIT_R0, SLJIT_R2);
		sljit_emit_op2(C, SLJIT_LSHR, SLJIT_R1, 0, SLJIT_R0, 0, SLJIT_IMM, 32);
		op2i(SLJIT_AND32, SLJIT_R1, SLJIT_R1, 1);
		st(o_t, SLJIT_R1);
		st(R(n), SLJIT_R0);
	}
	void fcall1(void *fn, int n)
	{
		sljit_emit_op1(C, SLJIT_MOV, SLJIT_R0, 0, SLJIT_S0, 0);
		sljit_emit_op1(C, SLJIT_MOV32, SLJIT_R1, 0, SLJIT_IMM, n);
		call(SLJIT_ARGS2V(P, 32), fn);
	}
	void fbin(sljit_s32 o, int n, int m)
	{
		sljit_emit_fop1(C, SLJIT_MOV_F32, SLJIT_FR0, 0, SLJIT_MEM1(SLJIT_S0), FR(n));
		sljit_emit_fop1(C, SLJIT_MOV_F32, SLJIT_FR1, 0, SLJIT_MEM1(SLJIT_S0), FR(m));
		sljit_emit_fop2(C, o, SLJIT_FR0, 0, SLJIT_FR0, 0, SLJIT_FR1, 0);
		sljit_emit_fop1(C, SLJIT_MOV_F32, SLJIT_MEM1(SLJIT_S0), FR(n), SLJIT_FR0, 0);
#if defined(SLJIT_CONFIG_X86) && SLJIT_CONFIG_X86
		// ARM64's default NaN, as the interpreter's dn() (sh4.cpp): a NaN result stored as 0x7FC00000
		sljit_jump *ok = sljit_emit_fcmp(C, SLJIT_ORDERED | SLJIT_32, SLJIT_FR0, 0, SLJIT_FR0, 0);
		sti(FR(n), 0x7FC00000);
		sljit_set_label(ok, sljit_emit_label(C));
#endif
	}
	// 32-bit FP load to state offset dst from the address in R0 (SZ=0), or the pair (SZ=1, address kept in S3)
	void fload(sljit_sw dst, bool pair)
	{
		if (!pair) { mem_read(4, false); st(dst, SLJIT_R0); return; }
		sljit_emit_op1(C, SLJIT_MOV32, SLJIT_S3, 0, SLJIT_R0, 0);
		mem_read(4, false); st(dst, SLJIT_R0);
		op2i(SLJIT_ADD32, SLJIT_R0, SLJIT_S3, 4);
		mem_read(4, false); st(dst + 4, SLJIT_R0);
	}
	void fstore(sljit_sw src, bool pair)
	{
		if (!pair) { ld(SLJIT_R2, src); mem_write(4); return; }
		sljit_emit_op1(C, SLJIT_MOV32, SLJIT_S3, 0, SLJIT_R0, 0);
		ld(SLJIT_R2, src); mem_write(4);
		op2i(SLJIT_ADD32, SLJIT_R0, SLJIT_S3, 4);
		ld(SLJIT_R2, src + 4); mem_write(4);
	}

	enum { F_NO, F_FD, F_FD_PR, F_SZ };   // which guard: none (not an FPU form here), FD, FD and PR, FD and SZ forms
	static int fp_kind(u16 op)
	{
		if (!op_timing[op].fp) return F_NO;
		switch (op >> 12)
		{
		case 0x0: return (op & 0xFF) == 0x5A || (op & 0xFF) == 0x6A ? F_FD : F_NO;   // sts fpul/fpscr,Rn
		case 0x4:
			switch (op & 0xFF) { case 0x5A: case 0x56: case 0x52: case 0x62: return F_FD; }   // lds/sts fpul, sts.l fpscr
			return F_NO;
		case 0xF:
			switch (op & 0xF)
			{
			case 0x0: case 0x1: case 0x2: case 0x3: case 0x4: case 0x5: case 0xE: return F_FD_PR;
			case 0x6: case 0x7: case 0x8: case 0x9: case 0xA: case 0xB: case 0xC: return F_SZ;
			case 0xD:
				switch ((op >> 4) & 0xF)
				{
				case 0x0: case 0x1: case 0x4: return F_FD;
				case 0x2: case 0x3: case 0x5: case 0x6: case 0x7: case 0x8: case 0x9: case 0xA: case 0xB: case 0xE: return F_FD_PR;
				case 0xF:
					if (op == 0xF3FD) return F_FD;                       // fschg
					if (op == 0xFBFD) return F_FD;                       // frchg
					if ((op & 0x0300) == 0x0100 || (op & 0x0100) == 0) return F_FD_PR;   // ftrv, fsca
					return F_NO;
				}
				return F_NO;
			}
		}
		return F_NO;
	}

	// The FPU form's effect, given the guard passed (sz: the SZ=1 form of a move)
	void fbody(u16 op, bool sz)
	{
		const int n = n_of(op), m = m_of(op);
		switch (op >> 12)
		{
		case 0x0:
			ld(SLJIT_R0, (op & 0xFF) == 0x5A ? o_fpul : o_fpscr); st(R(n), SLJIT_R0);   // sts fpul/fpscr,Rn
			return;
		case 0x4:
			switch (op & 0xFF)
			{
			case 0x5A: ld(SLJIT_R0, R(n)); st(o_fpul, SLJIT_R0); return;                // lds Rn,fpul
			case 0x56:                                                                   // lds.l @Rn+,fpul
				ld(SLJIT_R0, R(n)); mem_read(4, false); st(o_fpul, SLJIT_R0);
				ld(SLJIT_R0, R(n)); op2i(SLJIT_ADD32, SLJIT_R0, SLJIT_R0, 4); st(R(n), SLJIT_R0);
				return;
			case 0x52: case 0x62:                                                        // sts.l fpul/fpscr,@-Rn
				ld(SLJIT_R2, (op & 0xFF) == 0x52 ? o_fpul : o_fpscr);
				pre_dec_store(n, 4);
				return;
			}
			return;
		}
		switch (op & 0xF)
		{
		case 0x0: fbin(SLJIT_ADD_F32, n, m); return;
		case 0x1: fbin(SLJIT_SUB_F32, n, m); return;
		case 0x2: fbin(SLJIT_MUL_F32, n, m); return;
		case 0x3: fbin(SLJIT_DIV_F32, n, m); return;
		case 0x4: case 0x5:   // fcmp/eq (FRm == FRn), fcmp/gt (FRn > FRm); false on NaN
		{
			const bool eq = (op & 0xF) == 4;
			sljit_emit_fop1(C, SLJIT_MOV_F32, SLJIT_FR0, 0, SLJIT_MEM1(SLJIT_S0), FR(n));
			sljit_emit_fop1(C, SLJIT_MOV_F32, SLJIT_FR1, 0, SLJIT_MEM1(SLJIT_S0), FR(m));
			sljit_emit_fop1(C, SLJIT_CMP_F32 | (eq ? SLJIT_SET_ORDERED_EQUAL : SLJIT_SET_ORDERED_GREATER),
			                SLJIT_FR0, 0, SLJIT_FR1, 0);
			set_t(eq ? SLJIT_ORDERED_EQUAL : SLJIT_ORDERED_GREATER);
			return;
		}
		case 0x6:   // fmov @(R0,Rm),FRn
			ld(SLJIT_R0, R(m)); ld(SLJIT_R1, R(0)); op2(SLJIT_ADD32, SLJIT_R0, SLJIT_R0, SLJIT_R1);
			fload(sz ? PAIR(n) : FR(n), sz);
			return;
		case 0x7:   // fmov FRm,@(R0,Rn)
			ld(SLJIT_R0, R(0)); ld(SLJIT_R1, R(n)); op2(SLJIT_ADD32, SLJIT_R0, SLJIT_R0, SLJIT_R1);
			fstore(sz ? PAIR(m) : FR(m), sz);
			return;
		case 0x8:   // fmov @Rm,FRn
			ld(SLJIT_R0, R(m));
			fload(sz ? PAIR(n) : FR(n), sz);
			return;
		case 0x9:   // fmov @Rm+,FRn
			ld(SLJIT_R0, R(m));
			fload(sz ? PAIR(n) : FR(n), sz);
			ld(SLJIT_R0, R(m)); op2i(SLJIT_ADD32, SLJIT_R0, SLJIT_R0, sz ? 8 : 4); st(R(m), SLJIT_R0);
			return;
		case 0xA:   // fmov FRm,@Rn
			ld(SLJIT_R0, R(n));
			fstore(sz ? PAIR(m) : FR(m), sz);
			return;
		case 0xB:   // fmov FRm,@-Rn (Rn moves after the store)
			ld(SLJIT_R0, R(n)); op2i(SLJIT_SUB32, SLJIT_R0, SLJIT_R0, sz ? 8 : 4);
			sljit_emit_op1(C, SLJIT_MOV32, SLJIT_S3, 0, SLJIT_R0, 0);   // (never S2: a branch's target, in slots)
			fstore(sz ? PAIR(m) : FR(m), sz);                             // (the pair form keeps the same S3)
			st(R(n), SLJIT_S3);
			return;
		case 0xC:   // fmov FRm,FRn (the bits)
			ld(SLJIT_R0, sz ? PAIR(m) : FR(m)); st(sz ? PAIR(n) : FR(n), SLJIT_R0);
			if (sz) { ld(SLJIT_R0, PAIR(m) + 4); st(PAIR(n) + 4, SLJIT_R0); }
			return;
		case 0xE: { sljit_emit_op1(C, SLJIT_MOV, SLJIT_R0, 0, SLJIT_S0, 0); sljit_emit_op1(C, SLJIT_MOV32, SLJIT_R1, 0, SLJIT_IMM, n);
			sljit_emit_op1(C, SLJIT_MOV32, SLJIT_R2, 0, SLJIT_IMM, m); call(SLJIT_ARGS3V(P, 32, 32), (void *)h_fmac); return; }
		case 0xD:
			switch ((op >> 4) & 0xF)
			{
			case 0x0: ld(SLJIT_R0, o_fpul); st(FR(n), SLJIT_R0); return;                // fsts
			case 0x1: ld(SLJIT_R0, FR(n)); st(o_fpul, SLJIT_R0); return;                // flds
			case 0x2:                                                                    // float
				sljit_emit_fop1(C, SLJIT_CONV_F32_FROM_S32, SLJIT_FR0, 0, SLJIT_MEM1(SLJIT_S0), o_fpul);
				sljit_emit_fop1(C, SLJIT_MOV_F32, SLJIT_MEM1(SLJIT_S0), FR(n), SLJIT_FR0, 0);
				return;
			case 0x3: fcall1((void *)h_ftrc, n); return;
			case 0x4: ld(SLJIT_R0, FR(n)); op2i(SLJIT_XOR32, SLJIT_R0, SLJIT_R0, 0x80000000); st(FR(n), SLJIT_R0); return;
			case 0x5: ld(SLJIT_R0, FR(n)); op2i(SLJIT_AND32, SLJIT_R0, SLJIT_R0, 0x7FFFFFFF); st(FR(n), SLJIT_R0); return;
			case 0x6: fcall1((void *)h_fsqrt, n); return;
			case 0x7: fcall1((void *)h_fsrra, n); return;                               // fsrra
			case 0x8: sti(FR(n), 0); return;                                             // fldi0
			case 0x9: sti(FR(n), 0x3F800000); return;                                    // fldi1
			case 0xA: case 0xB: return;                                                  // fcnvsd, fcnvds: PR=1 only
			case 0xE: fcall1((void *)h_fipr, n); return;
			case 0xF:
				if (op == 0xF3FD) { ld(SLJIT_R0, o_fpscr); op2i(SLJIT_XOR32, SLJIT_R0, SLJIT_R0, sh4::FPSCR_SZ); st(o_fpscr, SLJIT_R0); return; }
				if (op == 0xFBFD) { sljit_emit_op1(C, SLJIT_MOV, SLJIT_R0, 0, SLJIT_IMM, (sljit_sw)&cpu); call(SLJIT_ARGS1V(P), (void *)h_frchg); return; }
				fcall1((op & 0x0300) == 0x0100 ? (void *)h_ftrv : (void *)h_fsca, n);
				return;
			}
		}
	}

	// An FPU form natively, with its guard; false if it isn't one
	bool fp(u32 off, u16 op)
	{
		const int k = fp_kind(op);
		if (k == F_NO) return false;
		ld(SLJIT_R0, o_sr);
		op2i(SLJIT_AND32, SLJIT_R0, SLJIT_R0, sh4::SR_FD);
		if (k == F_FD_PR)
		{
			ld(SLJIT_R1, o_fpscr);
			op2i(SLJIT_AND32, SLJIT_R1, SLJIT_R1, sh4::FPSCR_PR);
			op2(SLJIT_OR32, SLJIT_R0, SLJIT_R0, SLJIT_R1);
		}
		sljit_jump *slow = sljit_emit_cmp(C, SLJIT_NOT_EQUAL | SLJIT_32, SLJIT_R0, 0, SLJIT_IMM, 0);
		bool stores = (op >> 12) == 0x4 ? ((op & 0xFF) == 0x52 || (op & 0xFF) == 0x62)
			: (op >> 12) == 0xF && ((op & 0xF) == 0x7 || (op & 0xF) == 0xA || (op & 0xF) == 0xB);
		if (k == F_SZ)
		{
			ld(SLJIT_R0, o_fpscr);
			op2i(SLJIT_AND32, SLJIT_R0, SLJIT_R0, sh4::FPSCR_SZ);
			sljit_jump *z1 = sljit_emit_cmp(C, SLJIT_NOT_EQUAL | SLJIT_32, SLJIT_R0, 0, SLJIT_IMM, 0);
			fbody(op, false);
			timing(op);
			tail(off + 2, false, stores);
			sljit_set_label(z1, sljit_emit_label(C));
			fbody(op, true);
		}
		else
			fbody(op, false);
		timing(op);
		tail(off + 2, false, stores);
		sljit_set_label(slow, sljit_emit_label(C));
		helper(off, op, false);
		return true;
	}

	// VF4_REC_SKIP=0123...: opcode groups (top hex digit) left to the handler; VF4_REC_NOBRANCH=1: branches too
	const char *skip = getenv("VF4_REC_SKIP");
	const bool nobranch = getenv("VF4_REC_NOBRANCH") != nullptr;
	const bool nofp = getenv("VF4_REC_NOFP") != nullptr;   // VF4_REC_NOFP=1: the FPU through the handler
	const char *brk = getenv("VF4_REC_BR");   // (debugging) only these branch kinds: c bt/bf, s bt/s bf/s, a bra/bsr, i indirect
	bool br_on(char k) const { return !brk || strchr(brk, k); }
	bool skipped(u16 op) const
	{
		if (!skip) return false;
		const char hx[] = "0123456789ABCDEF";
		return strchr(skip, hx[op >> 12]) != nullptr;
	}

	void insn(u32 off, u16 op, bool next_follows)
	{
		if (native_only && !skipped(op))
		{
			if (!nobranch && branch(off, op, next_follows)) { natives++; return; }
			if (!nofp && fp(off, op)) { natives++; return; }
			if (simple(op))
			{
				bool w = body(off, op);
				timing(op);
				tail(off + 2, next_follows, w);
				natives++;
				return;
			}
		}
		helper(off, op, next_follows);
	}

	void *result = nullptr;
	bool build(const std::vector<u32> &addrs, Stats &stats)
	{
		C = sljit_create_compiler(nullptr);
		if (!C) return false;
		lab.assign((hi - lo) / 2, nullptr);
		rec.label.assign((hi - lo) / 2, 0);   // (its address is in the dispatcher: filled in place below)
		// entry(state, label): RAM's base in S1, then straight to the instruction's code
		// S0 the state, S1 RAM's base, S2 an indirect branch's target, S3 a pre-decrement store's address
		// (S4-S7: the counters, see flush)
		sljit_emit_enter(C, 0, SLJIT_ARGS2V(P, W), 4 | SLJIT_ENTER_FLOAT(2), SAVEDS, 0);
		sljit_emit_op1(C, SLJIT_MOV, SLJIT_R0, 0, SLJIT_S1, 0);
		sljit_emit_op1(C, SLJIT_MOV, SLJIT_S1, 0, SLJIT_IMM, (sljit_sw)ram);
		reload();
		if (COUNTERS_IN_REGS) sljit_emit_op1(C, SLJIT_MOV, IC, 0, SLJIT_IMM, 0);
		sljit_emit_ijump(C, SLJIT_JUMP, SLJIT_R0, 0);
		// the wait loops: short backward conditional branches (bt, bf, bt/s, bf/s) to compiled code
		std::map<u32, Spin *> heads;
		if (!getenv("VF4_REC_NOSPIN"))
			for (u32 b : addrs)
			{
				const u16 op = op_at(ram, b);
				if ((op & 0xF900) != 0x8900) continue;   // 89, 8B, 8D, 8F
				const u32 t = b + 4 + (u32)(simm8(op) * 2);
				if (t >= b || b - t > 128 || !compiled(t) || heads.count(t)) continue;
				rec.spins.push_back(std::make_unique<Spin>());
				rec.spins.back()->head = mirror | t;
				heads[t] = rec.spins.back().get();
			}
		for (size_t i = 0; i < addrs.size(); i++)
		{
			const u32 off = addrs[i];
			lab[(off - lo) >> 1] = sljit_emit_label(C);
			auto hd = heads.find(off);
			if (hd != heads.end())
			{
				Spin *sp = hd->second;
				sljit_emit_op1(C, SLJIT_MOV_U8, SLJIT_R0, 0, SLJIT_MEM0(), (sljit_sw)&sp->disabled);
				sljit_jump *off1 = sljit_emit_cmp(C, SLJIT_NOT_EQUAL, SLJIT_R0, 0, SLJIT_IMM, 0);
				sljit_emit_op1(C, SLJIT_MOV, SLJIT_R0, 0, SLJIT_IMM, (sljit_sw)&rec);
				sljit_emit_op1(C, SLJIT_MOV, SLJIT_R1, 0, SLJIT_IMM, (sljit_sw)sp);
				flush();
				call(SLJIT_ARGS2(32, P, P), (void *)h_spin);
				reload();
				sljit_jump *off2 = sljit_emit_cmp(C, SLJIT_EQUAL | SLJIT_32, SLJIT_R0, 0, SLJIT_IMM, 0);
				// it ran: the end of the slice, else on at PC
				to_exit.push_back(sljit_emit_cmp(C, SLJIT_SIG_LESS_EQUAL | SLJIT_32, CC, 0, SLJIT_IMM, 0));
				to_dispatch.push_back(sljit_emit_jump(C, SLJIT_JUMP));
				sljit_label *go = sljit_emit_label(C);
				sljit_set_label(off1, go);
				sljit_set_label(off2, go);
			}
			const bool next_follows = i + 1 < addrs.size() && addrs[i + 1] == off + 2;
			insn(off, op_at(ram, off), next_follows);
		}
		sljit_label *exit = sljit_emit_label(C);
		flush();
		sljit_emit_return_void(C);
		// the dispatcher: PC's label from the table (PC - (mirror | lo), halved), else out
		sljit_label *dispatch = sljit_emit_label(C);
		ld(SLJIT_R0, o_pc);
		op2i(SLJIT_SUB32, SLJIT_R0, SLJIT_R0, mirror | lo);
		sljit_jump *none1 = sljit_emit_cmp(C, SLJIT_GREATER_EQUAL | SLJIT_32, SLJIT_R0, 0, SLJIT_IMM, hi - lo);
		sljit_emit_op2u(C, SLJIT_AND32 | SLJIT_SET_Z, SLJIT_R0, 0, SLJIT_IMM, 1);
		sljit_jump *none2 = sljit_emit_jump(C, SLJIT_NOT_ZERO);
		sljit_emit_op1(C, SLJIT_MOV_U32, SLJIT_R0, 0, SLJIT_R0, 0);
		sljit_emit_op2(C, SLJIT_LSHR, SLJIT_R0, 0, SLJIT_R0, 0, SLJIT_IMM, 1);
		sljit_emit_op1(C, SLJIT_MOV, SLJIT_R1, 0, SLJIT_IMM, (sljit_sw)rec.label.data());
		sljit_emit_op1(C, SLJIT_MOV, SLJIT_R0, 0, SLJIT_MEM2(SLJIT_R1, SLJIT_R0), SLJIT_WORD_SHIFT);
		sljit_jump *none3 = sljit_emit_cmp(C, SLJIT_EQUAL, SLJIT_R0, 0, SLJIT_IMM, 0);
		sljit_emit_ijump(C, SLJIT_JUMP, SLJIT_R0, 0);
		sljit_set_label(none1, exit);
		sljit_set_label(none2, exit);
		sljit_set_label(none3, exit);
		for (const Stub &s : stubs)
		{
			sljit_set_label(s.from, sljit_emit_label(C));
			sti(o_pc, s.pc);
			to_exit.push_back(sljit_emit_jump(C, SLJIT_JUMP));
		}
		for (sljit_jump *j : to_exit) sljit_set_label(j, exit);
		for (sljit_jump *j : to_dispatch) sljit_set_label(j, dispatch);
		for (auto &[j, t] : to_label) sljit_set_label(j, lab[(t - lo) >> 1]);
		void *code = sljit_generate_code(C, 0, nullptr);
		if (!code)
		{
			sljit_free_compiler(C);
			return false;
		}
		stats.code_bytes = sljit_get_generated_code_size(C);
		for (u32 off : addrs)
			rec.label[(off - lo) >> 1] = sljit_get_label_addr(lab[(off - lo) >> 1]);
		// (VF4_REC_SYMS=FILE: each instruction's native address and its SH-4 address, for reading a profiler's samples
		// of the native code; appended, one build after another)
		if (const char *syms = getenv("VF4_REC_SYMS"))
			if (FILE *f = fopen(syms, "a"))
			{
				fprintf(f, "build %p %zu\n", code, (size_t)stats.code_bytes);
				for (u32 off : addrs)
					fprintf(f, "%llx %08x\n", (unsigned long long)sljit_get_label_addr(lab[(off - lo) >> 1]), mirror | off);
				fclose(f);
			}
		sljit_free_compiler(C);
		result = code;
		return true;
	}
};

} // namespace

Rec::Rec(const Map &map) : map_(map)
{
	pages.assign(RAM_SIZE >> 12, 0);
	code_pages = pages.data();
	seed_bits.assign(RAM_SIZE / 16, 0);
	boot_bits.assign(RAM_SIZE / 16, 0);
	auto mark = [&](std::vector<u8> &bits, const u32 *list, size_t n) {
		for (size_t i = 0; i < n; i++)
		{
			const u32 s = list[i];
			if (Cpu::in_ram(s) && (s & 0xFE000000) == map.mirror)
			{
				const u32 h = (s & 0x1FFFFFF) >> 1;
				bits[h >> 3] |= (u8)(1 << (h & 7));
			}
		}
	};
	mark(seed_bits, map.seeds, map.count);
	mark(boot_bits, map.boot_seeds, map.boot_count);
}

std::vector<u32> Rec::seed_list(const Cpu &c) const
{
	std::vector<u32> seeds;
	if (!game_entry || game_started)
		seeds.assign(map_.seeds, map_.seeds + map_.count);
	if (c.s.instructions < map_.boot_end && !getenv("VF4_REC_NOBOOT"))
		seeds.insert(seeds.end(), map_.boot_seeds, map_.boot_seeds + map_.boot_count);
	return seeds;
}

Rec::~Rec()
{
	if (code) sljit_free_code(code, nullptr);
	for (Kept &k : kept) sljit_free_code(k.code, nullptr);
}

namespace {
// a walked program: its addresses and the instructions there
u64 program_hash(const u8 *ram, const std::vector<u32> &addrs)
{
	u64 h = 0x9E3779B97F4A7C15ull ^ addrs.size();
	for (u32 off : addrs)
		h = (h ^ ((u64)off << 16 | op_at(ram, off))) * 0x100000001B3ull;
	return h;
}
} // namespace

void Rec::keep()
{
	if (!code) return;
	if (game_entry && !game_started)   // (the boot's: not coming back, and big, RAM most of it walked)
	{
		sljit_free_code(code, nullptr);
		code = nullptr;
		entry = nullptr;
		built_ = false;
		return;
	}
	Kept k;
	k.code = code;
	k.lo = lo, k.hi = hi;
	k.program = program;
	k.label.swap(label);   // (moved, not copied: the dispatcher has its address)
	k.compiled.swap(compiled);
	k.is_code.swap(is_code);
	k.spins.swap(spins);   // (the native code has theirs)
	k.stats = stats;
	code = nullptr;
	entry = nullptr;
	built_ = false;
	for (size_t i = 0; i < kept.size(); i++)
		if (kept[i].program == k.program) { sljit_free_code(kept[i].code, nullptr); kept.erase(kept.begin() + ptrdiff_t(i)); break; }
	kept.push_back(std::move(k));
	if (kept.size() > KEEP)
	{
		sljit_free_code(kept.front().code, nullptr);
		kept.erase(kept.begin());
	}
}

bool Rec::in_ram(const Kept &k) const
{
	for (size_t j = 0; j < k.is_code.size(); j++)
		if (k.is_code[j] && op_at(cpu->ram, k.lo + u32(j) * 2) != k.compiled[j]) return false;
	return true;
}

bool Rec::recall(u64 h)
{
	for (size_t i = 0; i < kept.size(); i++)
	{
		if (kept[i].program != h) continue;
		if (!in_ram(kept[i])) return false;   // (the hash's word checked)
		Kept k = std::move(kept[i]);
		kept.erase(kept.begin() + ptrdiff_t(i));
		keep();   // (the one running, in its place)
		code = k.code;
		entry = reinterpret_cast<void (*)(State *, uintptr_t)>(code);
		lo = k.lo, hi = k.hi;
		program = k.program;
		label.swap(k.label);
		compiled.swap(k.compiled);
		is_code.swap(k.is_code);
		spins.swap(k.spins);
		// (its wait loops proved again: a proof checks the state and the data its round touched, not code its round
		// called that the build doesn't hold, and that may be another program's now)
		for (const std::unique_ptr<Spin> &sp : spins) sp->proof[0].proven = sp->proof[1].proven = false;
		stats = k.stats;
		bad.assign(compiled.size(), 0);
		std::fill(pages.begin(), pages.end(), 0);
		watch_lost++;   // (the save states' watch on RAM went with it, as at a build)
		for (size_t j = 0; j < is_code.size(); j++)
			if (is_code[j]) pages[(lo + u32(j) * 2) >> 12] = 1;
		mismatched = 0;
		built_ = true;
		recalls++;
		if (getenv("VF4_REC_LOG"))
			fprintf(stderr, "rec: build of program %016llX taken back at instruction %llu\n", (unsigned long long)h, (unsigned long long)cpu->s.instructions);
		return true;
	}
	return false;
}

bool Rec::build(Cpu &c)
{
	auto t0 = std::chrono::steady_clock::now();
	cpu = &c;
	std::vector<u32> addrs = analyse(c.ram, map_.mirror, seed_list(c));
	if (addrs.empty())
		return false;
	keep();   // (the build running till now: its program may come back)
	lo = addrs.front();
	hi = addrs.back() + 2;
	const size_t n = (hi - lo) / 2;
	is_code.assign(n, 0);
	bad.assign(n, 0);
	compiled.assign(n, 0);
	for (u32 off : addrs)
	{
		is_code[(off - lo) >> 1] = 1;
		compiled[(off - lo) >> 1] = op_at(c.ram, off);
	}
	std::fill(pages.begin(), pages.end(), 0);
	watch_lost++;   // (the save states' watch on RAM went with it)
	for (u32 off : addrs)
		pages[off >> 12] = 1;
	spins.clear();
	Gen g(*this, c, c.ram, map_.mirror, lo, hi, is_code, pages.data());
	Stats st;
	if (!g.build(addrs, st))
		return false;
	code = g.result;
	program = program_hash(c.ram, addrs);
	recall_gap = QUIET / 10;   // (the next swap's walks a field apart again)
	entry = reinterpret_cast<void (*)(State *, uintptr_t)>(code);
	mismatched = 0;
	built_ = true;
	builds++;
	st.instructions = addrs.size();
	st.native = g.natives;
	st.ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
	stats = st;
	if (getenv("VF4_REC_LOG"))
		fprintf(stderr, "rec: build %llu at instruction %llu (PC %08X): %zu instructions, %.1f ms, %zu KB of code, %u KB of labels, %zu kept\n", (unsigned long long)builds,
		        (unsigned long long)c.s.instructions, c.s.pc, addrs.size(), st.ms, st.code_bytes / 1024, (hi - lo) / 2 * 8 / 1024, kept.size());
	return true;
}

bool Rec::run(Cpu &c)
{
	const u32 pc = c.s.pc;
	if (game_entry && !game_started && pc == game_entry)
	{
		game_started = true;   // (the game's own program from here: built again with its seeds)
		for (Kept &k : kept) sljit_free_code(k.code, nullptr);   // (the boot's builds: not coming back)
		kept.clear();
		if (code) sljit_free_code(code, nullptr), code = nullptr;
		built_ = false;
		pending_hash = 0;
		last_check = 0;
	}
	if (!built_ || mismatched)
	{
		// (re)build once the program, as RAM now holds it, has stayed the same: at a seed, every QUIET instructions the
		// map is walked again and the code it finds hashed; two walks in a row alike, and it is compiled. (Writes to RAM
		// the last build compiled but the program no longer reaches don't hold the build back.)
		// A program a kept build was made from is taken back at the first walk that finds it: every QUIET / 10
		// instructions (a field or so) while there are any, RAM is checked against them, and walked if one matches; a
		// walk that finds another program (a kept build's code all there, more besides) waits twice as long next time,
		// up to QUIET, so it isn't walked again every field
		bool ok = false;
		const bool full = c.s.instructions - last_check >= QUIET;
		if (is_seed(pc) && (full || (!kept.empty() && c.s.instructions - last_recall >= recall_gap)))
		{
			last_recall = c.s.instructions;
			bool walk = full;
			for (size_t i = 0; i < kept.size() && !walk; i++) walk = in_ram(kept[i]);
			if (walk)
			{
				walks++;
				const u64 h = program_hash(c.ram, analyse(c.ram, map_.mirror, seed_list(c)));
				ok = recall(h);
				recall_gap = ok ? QUIET / 10 : std::min(QUIET, recall_gap * 2);
				if (!ok && full)
				{
					last_check = c.s.instructions;
					ok = h == pending_hash && build(c);
					pending_hash = h;
				}
			}
		}
		if (!ok)
		{
			if (built_) interp_disabled++;
			else interp_unbuilt++;
			return false;
		}
		pending_hash = 0;
	}
	const u32 off = pc & 0x1FFFFFF;
	if (!Cpu::in_ram(pc) || (pc & 0xFE000000) != map_.mirror || off < lo || off >= hi || (off & 1))
	{
		interp_outside++;
		return false;
	}
	const uintptr_t l = label[(off - lo) >> 1];
	if (!l)
	{
		interp_unmapped++;
		if (collect) collect[off >> 1] = 1;
		if (unmapped.size() < 64 && std::find(unmapped.begin(), unmapped.end(), pc) == unmapped.end())
			unmapped.push_back(pc);
		return false;
	}
	entries++;
	entry(&c.s, l);
	return true;
}

void Rec::arm_watch()
{
	for (u8 &p : pages) p |= 2;
}

void Rec::code_written(u32 off, u32 len)
{
	if (dirty_gen && len)
		for (u32 p = off >> 12, e = (off + len - 1) >> 12; p <= e && p < pages.size(); p++)
			if (pages[p] & 2) { pages[p] &= ~2; dirty_gen[p] = *dirty_now; }
	if (!built_)
		return;
	for (u32 a = off & ~1u; a < off + len; a += 2)
	{
		if (a < lo || a >= hi || !is_code[(a - lo) >> 1])
			continue;
		const size_t i = (a - lo) >> 1;
		const bool now = op_at(cpu->ram, a) != compiled[i];
		if (now != (bool)bad[i])
		{
			bad[i] = now;
			if (now && mismatched == 0 && getenv("VF4_REC_LOG"))
				fprintf(stderr, "rec: off at instruction %llu (write to %08X, PC %08X)\n",
				        (unsigned long long)cpu->s.instructions, map_.mirror | a, cpu->s.pc);
			if (now) mismatched++;
			else mismatched--;
			static const bool log = getenv("VF4_REC_LOG") != nullptr;
			static int logged = 0;
			if (log && now && logged < (getenv("VF4_REC_LOGN") ? atoi(getenv("VF4_REC_LOGN")) : 40))
			{
				logged++;
				fprintf(stderr, "rec: compiled code at %08X written (instruction %llu, PC %08X)\n", map_.mirror | a,
				        (unsigned long long)cpu->s.instructions, cpu->s.pc);
			}
			last_change = cpu->s.instructions;
		}
	}
}

void print_profile(FILE *f)
{
	if (!PROFILE) return;
	std::map<std::string, u64> by;
	u64 total = 0;
	for (u32 op = 0; op < 0x10000; op++)
		if (prof[op]) { by[sh4::info((u16)op).name] += prof[op]; total += prof[op]; }
	std::vector<std::pair<u64, std::string>> v;
	for (auto &[k, n] : by) v.push_back({n, k});
	std::sort(v.rbegin(), v.rend());
	std::vector<std::pair<u64, u32>> br;
	for (auto &[a, n] : bus_reads) br.push_back({n, a});
	std::sort(br.rbegin(), br.rend());
	for (size_t i = 0; i < br.size() && i < 8; i++)
		fprintf(f, "rec: device reads (32-bit) at %08X: %llu\n", br[i].second, (unsigned long long)br[i].first);
	std::vector<std::pair<u64, u32>> bw;
	for (auto &[a, n] : bus_writes) bw.push_back({n, a});
	std::sort(bw.rbegin(), bw.rend());
	for (size_t i = 0; i < bw.size() && i < 8; i++)
		fprintf(f, "rec: device writes (32-bit) at %08X: %llu\n", bw[i].second, (unsigned long long)bw[i].first);
	fprintf(f, "rec: %llu instructions through the handler\n", (unsigned long long)total);
	for (size_t i = 0; i < v.size() && i < 25; i++)
		fprintf(f, "  %-28s %12llu\n", v[i].second.c_str(), (unsigned long long)v[i].first);
}

// ---- wait loops ----

namespace {

constexpr u32 MDST = 0x005F6C18;   // the Maple DMA status (changes only at a DMA's end, a slice-end event)

// What a round may touch: main RAM, and reads of the Maple DMA status
u32 mem_value(Cpu &c, u32 a, u32 size)
{
	if (Cpu::in_ram(a))
	{
		// (each size its own fixed copy: one load, where a copy of a variable size was a library call)
		const u8 *p = c.ram + (a & 0x1FFFFFF);
		if (size == 4) { u32 v; memcpy(&v, p, 4); return v; }
		if (size == 2) { u16 v; memcpy(&v, p, 2); return v; }
		return *p;
	}
	return size == 1 ? c.bus->read8(a) : size == 2 ? c.bus->read16(a) : c.bus->read32(a);
}

struct Watch
{
	Cpu *cpu;
	bool ok = true;
	std::vector<Spin::Access> acc;
	static void hook(void *ctx, u32 a, u32 size, bool write, u32 v)
	{
		Watch &w = *(Watch *)ctx;
		if (!w.ok) return;
		if (!Cpu::in_ram(a) && (write || (a & 0x1FFFFFFF) != MDST)) { w.ok = false; return; }
		const u32 now = mem_value(*w.cpu, a, size);
		if (write && now != v) { w.ok = false; return; }   // a store that changes memory
		if (w.acc.size() < 64) w.acc.push_back({a, size, now});
		else w.ok = false;
	}
};

// The state must be as it was: all of it but the counters that move every instruction (the cycles left, the
// memory-instruction count, the instructions run), compared as two ranges of the struct
// The interrupt controller's tables (irq_bit, irq_evt, level_bits: about half the state) are left out: they're only
// ever rebuilt from IPRA-IPRC (Cpu::rebuild_irq_table, at reset and on a priority write), which are compared, so two
// states with the same priorities have the same tables
bool same_state(const State &a, const State &b, bool but_unit = false)
{
	const size_t cc = offsetof(State, cycle_counter), lu = offsetof(State, last_unit);
	const size_t t0 = offsetof(State, irq_bit), t1 = offsetof(State, intevt);
	static_assert(offsetof(State, last_unit) + sizeof(int) == offsetof(State, mem_ops), "last_unit before mem_ops");
	static_assert(offsetof(State, irq_bit) > offsetof(State, iprc) && offsetof(State, level_bits) + sizeof(State::level_bits) == offsetof(State, intevt),
	              "the tables between the priorities and intevt");
	const u8 *pa = (const u8 *)&a, *pb = (const u8 *)&b;
	return memcmp(pa, pb, cc) == 0 && memcmp(pa + cc + 4, pb + cc + 4, t0 - cc - 4) == 0
		&& memcmp(pa + t1, pb + t1, lu - t1) == 0 && (but_unit || a.last_unit == b.last_unit);
}

bool charged(s64 count) { return count < 3; }

// How many whole rounds of cyc cycles and m memory instructions can be skipped from count b0 with the cycles left:
// each leaves at least one cycle (the last, partial round runs), and the count before every memory instruction in
// them stays on the proof's side of the charge without wrapping
s64 skippable(s64 cycles_left, s64 cyc, s64 m, s64 b0, bool proof_charged)
{
	if (cyc <= 0) return 0;
	s64 k = (cycles_left - 1) / cyc;
	if (m > 0)
	{
		if (charged(b0) != proof_charged) return 0;
		const s64 hi_ok = proof_charged ? 2 : (s64)INT32_MAX;
		k = std::min(k, (hi_ok - b0 + 1) / m);   // b0 + k m - 1 <= hi_ok
	}
	return k < 0 ? 0 : k;
}

void skip(State &s, Spin &sp, const Spin::Proof &p, s64 k)
{
	if (k <= 0) return;
	s.cycle_counter -= (s32)(k * p.cyc);
	s.instructions += (u64)k * p.ins;
	s.mem_ops = (int)((u32)s.mem_ops + (u32)(k * p.mops));
	sp.skipped += (u64)k;
}

} // namespace

bool Rec::spin(Spin &sp)
{
	if (sp.disabled)
		return false;
	Cpu &c = *cpu;
	c.s.pc = sp.head;   // (the native code doesn't keep PC)

	// A proof that still holds: skip, and go on natively at the head
	static const bool noskip = getenv("VF4_REC_NOSKIP") != nullptr;   // (debugging) check rounds, skip none
	if (!noskip)
		for (Spin::Proof &p : sp.proof)
		{
			if (!p.proven || p.at.last_unit != c.s.last_unit) continue;
			bool holds = true;   // (the few memory values first: cheaper than the state)
			for (size_t i = 0; holds && i < p.acc.size(); i++)
				holds = mem_value(c, p.acc[i].addr, p.acc[i].size) == p.acc[i].value;
			holds = holds && same_state(c.s, p.at);
			if (holds)
			{
				sp.proofs_used++;
				skip(c.s, sp, p, skippable(c.s.cycle_counter, p.cyc, p.mops, c.s.mem_ops, p.charged));
				return false;
			}
			p.proven = false;
		}

	// Else a round on the interpreter, watched. The pairing of the first instruction depends on the last, so a
	// loop can come back with its unit alternating: then a second round, and the two are proved together.
	State before = c.s;
	Watch w{&c};
	c.watch = Watch::hook;
	c.watch_ctx = &w;
	int n = 0;
	for (int round = 1;; round++)
	{
		for (;;)
		{
			if (c.s.cycle_counter <= 0 || n >= 128) { w.ok = false; break; }
			const u32 pc = c.s.pc;
			u16 op;
			if (Cpu::in_ram(pc)) memcpy(&op, c.ram + (pc & 0x1FFFFFF), 2);
			else { w.ok = false; break; }
			if ((op >> 12) == 0xF && (op & 0xF) >= 0x6 && (op & 0xF) <= 0xB)
				w.ok = false;   // an FPU load or store (not watched)
			c.step_handler(pc, op);
			n++;
			if (c.s.pc == sp.head) break;
		}
		if (!w.ok || same_state(before, c.s) || round == 2 || !same_state(before, c.s, true))
			break;
	}
	c.watch = nullptr;
	sp.rounds++;
	const bool watched_ok = w.ok;
	if (w.ok)
		w.ok = same_state(before, c.s);
	static const char *dbg = getenv("VF4_REC_SPINDBG");   // (debugging) why a loop's checks fail: its head, hex
	if (dbg && !w.ok && strtoul(dbg, nullptr, 16) == sp.head && sp.fails < 12)
	{
		fprintf(stderr, "spin %08X: %s after %d instructions, PC %08X\n", sp.head,
		        watched_ok ? "state changed" : "watch or flow refused", n, c.s.pc);
		if (watched_ok)
			for (size_t i = 0; i < offsetof(State, mem_ops); i += 4)
				if (memcmp((const u8 *)&before + i, (const u8 *)&c.s + i, 4))
					fprintf(stderr, "  byte offset %zu: %08X -> %08X\n", i, *(const u32 *)((const u8 *)&before + i),
					        *(const u32 *)((const u8 *)&c.s + i));
	}
	if (!w.ok)
	{
		// a loop that keeps changing things is not a wait loop: left to the native code
		if (++sp.fails >= 8 + 4 * (sp.passes + sp.proofs_used)) sp.disabled = 1;
		return true;
	}
	sp.passes++;
	const s64 cyc = (s64)before.cycle_counter - c.s.cycle_counter;
	const s64 m = (s64)((u32)c.s.mem_ops - (u32)before.mem_ops);
	const s64 b0 = before.mem_ops;
	// the proof: only if the measured round's own memory instructions were all on one side of the charge
	if (cyc > 0 && (m == 0 || (charged(b0) == charged(b0 + m - 1) && b0 + m - 1 <= (s64)INT32_MAX)))
	{
		// the slot for this arriving unit (an empty or stale one, else in turn)
		int slot = -1;
		for (int i = 0; i < 2 && slot < 0; i++)
			if (sp.proof[i].proven && sp.proof[i].at.last_unit == before.last_unit) slot = i;
		for (int i = 0; i < 2 && slot < 0; i++)
			if (!sp.proof[i].proven) slot = i;
		if (slot < 0) { slot = sp.next_slot; sp.next_slot ^= 1; }
		Spin::Proof &p = sp.proof[slot];
		p.proven = true;
		p.charged = charged(b0);
		p.at = before;
		p.acc = std::move(w.acc);
		p.cyc = cyc;
		p.mops = m;
		p.ins = c.s.instructions - before.instructions;
		if (!noskip)
			skip(c.s, sp, p, skippable(c.s.cycle_counter, cyc, m, c.s.mem_ops, p.charged));
	}
	return true;
}

} // namespace sh4rec
