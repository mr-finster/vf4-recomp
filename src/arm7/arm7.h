// The AICA's ARM7DI sound CPU: an ARMv3/v4 interpreter (32-bit ARM state only, no Thumb), with the reference's
// timing (docs/step2-core.md): every instruction costs 6 ticks plus a few per memory access, shift by register,
// multiply step or branch, and the sound chip runs 512 ticks per sample.
//
// The register file is kept the way the reference keeps it, so that what it does at the edges (mode switches with
// a bad SPSR, user-mode MSR, banked transfers) comes out the same: 16 current registers, the other modes' banked
// copies in fixed slots, the PSRs, the flags in their own word, the address of the next instruction, and the FIQ
// line. tools/armcheck compares the whole file against the reference after each of a few million random
// instructions.
#pragma once
#include <cstdint>
#include <functional>
#include <memory>

namespace arm7 {

using u8 = uint8_t;
using u16 = uint16_t;
using u32 = uint32_t;
using u64 = uint64_t;
using s32 = int32_t;
using s64 = int64_t;

// Slots in the register file (the reference's numbering)
enum : int
{
	R_LR = 14, R_PC = 15, R_CPSR = 16, R_SPSR = 17,
	R13_IRQ = 18, R14_IRQ = 19, SPSR_IRQ = 20,
	R13_USR = 26, R14_USR = 27, R13_SVC = 28, R14_SVC = 29, SPSR_SVC = 30,
	R13_ABT = 31, R14_ABT = 32, SPSR_ABT = 33, R13_UND = 34, R14_UND = 35, SPSR_UND = 36,
	R8_FIQ = 37, R9_FIQ = 38, R10_FIQ = 39, R11_FIQ = 40, R12_FIQ = 41, R13_FIQ = 42, R14_FIQ = 43, SPSR_FIQ = 44,
	R_FLAGS = 45,       // N, Z, C, V in bits 31-28
	R_NEXT_PC = 46,     // the address of the next instruction
	R_FIQ_PENDING = 47, // the FIQ line, gated by the F bit
	R_COUNT = 50,
};

// The sound chip's memory as the ARM sees it (24-bit addresses: sound RAM below 0x800000, registers above)
struct Bus
{
	virtual u32 fetch32(u32 addr) = 0;   // an instruction (the reference reads it straight from sound RAM)
	virtual u8 read8(u32 addr) = 0;
	virtual u16 read16(u32 addr) = 0;
	virtual u32 read32(u32 addr) = 0;
	virtual void write8(u32 addr, u8 v) = 0;
	virtual void write16(u32 addr, u16 v) = 0;
	virtual void write32(u32 addr, u32 v) = 0;
	virtual ~Bus() = default;

	// If set, instructions are read straight from here, at (addr & code_mask), instead of through fetch32 (which
	// must then do the same thing)
	const u8 *code = nullptr;
	u32 code_mask = 0;
	// If set, a data access whose address, masked by ram_addr_mask, is below ram_size (a power of two) goes
	// straight to ram instead of through the calls above (which must then do the same thing): the address aligned
	// down to the access size, an unaligned word load rotated
	u8 *ram = nullptr;
	u32 ram_size = 0, ram_addr_mask = 0;
	// If set, each 4 KB page of ram written straight is marked with *ram_gen_now (save states)
	u32 *ram_gen = nullptr;
	const u32 *ram_gen_now = nullptr;
};

class Cpu
{
public:
	Cpu();
	~Cpu();
	u32 r[R_COUNT] = {};
	int mode = 0x13;
	bool irq_enable = true, fiq_enable = false;
	bool enabled = false;   // out of reset (the AICA's ARMRST)
	bool fiq_line = false;  // the AICA's interrupt output (the reference's e68k_out)
	int ticks = 0;          // the reference's arm7ClockTicks: negative while there is time left
	Bus *bus = nullptr;
	std::function<void(u32 pc, u32 op)> on_exec;   // for traces: before each instruction, PC slot set
	// run() through the code compiled from the instructions it has run (arm7_jit.cpp, sljit), with Bus::code set
	// and no trace: the same results as the interpreter's, instruction for instruction. Off: VF4_ARM_NOJIT=1.
	bool jit_on = true;
	using Handler = void (*)(Cpu &, u32);
	static Handler handler(u32 op);    // the interpreter's for an instruction (the condition not tested)
	bool jit_test(u32 op);             // (tools/armcheck) execute(op) through compiled code; false: not compiled

	void reset();
	void set_enabled(bool on);         // reset when coming out of reset
	void set_fiq_line(bool on) { fiq_line = on; update_intc(); }
	void run(int cycles);              // runs while ticks < 0 after taking cycles off
	void step();                       // one instruction (with the FIQ check first), for tests
	void execute(u32 op);              // one instruction, the PC already moved past it

	// Flags
	bool N() const { return r[R_FLAGS] >> 31; }
	bool Z() const { return (r[R_FLAGS] >> 30) & 1; }
	bool C() const { return (r[R_FLAGS] >> 29) & 1; }
	bool V() const { return (r[R_FLAGS] >> 28) & 1; }
	void setN(bool b) { r[R_FLAGS] = (r[R_FLAGS] & ~(1u << 31)) | (u32)b << 31; }
	void setZ(bool b) { r[R_FLAGS] = (r[R_FLAGS] & ~(1u << 30)) | (u32)b << 30; }
	void setC(bool b) { r[R_FLAGS] = (r[R_FLAGS] & ~(1u << 29)) | (u32)b << 29; }
	void setV(bool b) { r[R_FLAGS] = (r[R_FLAGS] & ~(1u << 28)) | (u32)b << 28; }

	void update_cpsr();                // the CPSR word from the flags, mode and enables
	void update_flags();               // the flags and enables from the CPSR word
	void switch_mode(int new_mode, bool save);
	void fiq();
	void update_intc() { r[R_FIQ_PENDING] = fiq_line && fiq_enable; }
	template <class IO> void state_io(IO &io)   // save states (naomi2/state_io.h)
	{
		io.pod(r);
		io.pod(mode);
		io.pod(irq_enable);
		io.pod(fiq_enable);
		io.pod(enabled);
		io.pod(fiq_line);
		io.pod(ticks);
	}

private:
	friend struct Exec;                // the handlers execute() dispatches to (arm7.cpp)
	struct Jit;
	friend struct JitBuilder;
	std::unique_ptr<Jit> jit;
	void run_jit();
	void step_inline();
	void execute_inline(u32 op);
	// Data accesses: Bus::ram directly when it covers the address, the Bus calls otherwise
	u8 load8(u32 addr);
	u16 load16(u32 addr);
	u32 load32(u32 addr);
	void store8(u32 addr, u8 v);
	void store32(u32 addr, u32 v);
	bool condition(u32 op) const;
	// the operand form: 0 immediate, 1-4 register shifted by an immediate (LSL, LSR, ASR, ROR), 5-8 by a register
	void data_processing(u32 op, u32 opc, bool s, u32 form);
	void multiply(u32 op);
	void halfword(u32 op);
	// form: 0 immediate offset, 1-4 register offset shifted by an immediate (LSL, LSR, ASR, ROR)
	void single_transfer(u32 op, bool pre, bool up, bool byte, bool wb, bool load, u32 form);
	void block_transfer(u32 op);
	void msr(u32 op, u32 value, bool spsr);
	void branch_to(u32 target);
	void swi();
	void undefined();
};

} // namespace arm7
