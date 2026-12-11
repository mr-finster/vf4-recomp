// The Hitachi SH-4 (SH7091), as an interpreter: the reference for the recompiler and the fallback for code it lacks.
//
// It follows the reference build (Flycast's interpreter, docs/step2-core.md) instruction for instruction, including
// its timing model: slices of 448 cycles, an instruction costs its issue cycles unless it pairs with the one before,
// and device events and interrupts are handled at slice ends. Where the reference differs from a real SH-4, this
// core follows the reference; sh4.cpp marks each such place "Reference:".
//
// Register files are kept the way the reference keeps them, so the lockstep dumps compare word for word:
// r[0..7] is the active bank and r_bank[] the other one; fr[] is the active FP bank and xf[] the other one. The
// double DRn is fr[2n] (high word) and fr[2n+1] (low word).
#pragma once
#include <cstdint>

namespace sh4 {

using u8 = uint8_t;
using u16 = uint16_t;
using u32 = uint32_t;
using u64 = uint64_t;

// The cycles a slice of CPU time is (the reference's SH4_TIMESLICE): the CPU's, the recompiler's and the board's
// scheduler's (Scheduler::SLICE, checked the same in board.h)
inline constexpr int SLICE = 448;
using s32 = int32_t;
using s64 = int64_t;

// What the CPU sees outside itself: the board. Addresses are the SH-4's (with the area bits); the board maps them.
struct Bus
{
	virtual u16 fetch16(u32 addr) = 0;
	virtual u8 read8(u32 addr) = 0;
	virtual u16 read16(u32 addr) = 0;
	virtual u32 read32(u32 addr) = 0;
	virtual u64 read64(u32 addr) = 0;
	virtual void write8(u32 addr, u8 v) = 0;
	virtual void write16(u32 addr, u16 v) = 0;
	virtual void write32(u32 addr, u32 v) = 0;
	virtual void write64(u32 addr, u64 v) = 0;
	// pref to the store-queue area: the 32 bytes of queue (addr bit 5) go to the target the board works out
	virtual void storeQueue(u32 addr, const u32 data[8]) = 0;
	// The end of a 448-cycle slice: the board moves its clock on and runs due device events
	virtual void sliceEnd() = 0;
	// What a timer counter (TMU TCNTn) would read with cycle_counter cycles left in this slice, without reading it
	// (no underflow handled): the recompiler's skip of a wait loop that polls one. False if it can't say, or the
	// counter would have underflowed by then.
	virtual bool timer_at(u32 addr, s32 cycle_counter, u32 &v) { (void)addr; (void)cycle_counter; (void)v; return false; }
	// The slice ends to come at which no device event is due (each only moves the clock on 448 cycles), and passing
	// n of them so: the recompiler's skip of a wait loop across slices (with no interrupt pending, nothing else happens
	// at them)
	virtual s32 slices_free() { return 0; }
	virtual void slices_pass(s32 n) { (void)n; }
	virtual ~Bus() = default;
};

// Interrupt sources, in the reference's priority-table order (sh4_interrupts.cpp): within one priority level, a
// source later in this list wins.
enum Irq
{
	IRL_9, IRL_11, IRL_13, HUDI, GPIO, DMTE0, DMTE1, DMTE2, DMTE3, DMAE, TUNI0, TUNI1, TUNI2, TICPI2,
	RTC_ATI, RTC_PRI, RTC_CUI, SCI_ERI, SCI_RXI, SCI_TXI, SCI_TEI, SCIF_ERI, SCIF_RXI, SCIF_BRI, SCIF_TXI,
	WDT_ITI, REF_RCMI, REF_ROVI, IRQ_COUNT
};

// SR bits (T is kept apart, as the reference does)
enum : u32
{
	SR_T = 0x1, SR_S = 0x2, SR_IMASK = 0xF0, SR_Q = 0x100, SR_M = 0x200, SR_FD = 0x8000, SR_BL = 0x10000000,
	SR_RB = 0x20000000, SR_MD = 0x40000000, SR_MASK = 0x700083F2,
};
// FPSCR bits
enum : u32 { FPSCR_RM = 0x3, FPSCR_DN = 0x40000, FPSCR_PR = 0x80000, FPSCR_SZ = 0x100000, FPSCR_FR = 0x200000 };

struct State
{
	u32 r[16];
	u32 r_bank[8];
	float fr[16], xf[16];
	u32 pc, sr, t;          // sr without T; t is 0 or 1
	u32 gbr, vbr, ssr, spc, sgr, dbr, mach, macl, pr, fpscr, fpul;
	u32 sq[2][8];           // the store queues
	s32 cycle_counter;      // cycles left in this slice (the reference's cycle_counter)
	// interrupt controller (the reference's cached form, so the same source wins every time)
	u32 ipra, iprb, iprc;
	u32 irq_pend, irq_mask, srimask, interrupt_pend;
	u32 irq_bit[IRQ_COUNT];
	u32 irq_evt[32];
	u32 level_bits[16];
	u32 intevt, expevt, tra;
	// timing
	int last_unit;
	int mem_ops;            // Reference: memory instructions so far, wrapping (sh4.cpp, cost)
	u64 instructions;       // run since power-on
};

class Cpu;

// The recompiled code (src/rec): run() goes on at PC in native code while it can and says whether it ran anything;
// code_written() hears of every write to a page of main RAM that holds compiled code (to drop code the program
// changes). The CPU's own stores, the board's bus writes and its DMA engines all report.
struct Recompiler
{
	const u8 *code_pages = nullptr;   // per 4 KB page of main RAM: compiled code there (bit 0), watched (bit 1)
	// Save states' watch on main RAM (naomi2::Board::save_state): arm_watch() marks every page watched; the first
	// write to a watched page since sets dirty_gen[page] = *dirty_now and stops watching it. watch_lost counts the
	// times the watch was lost (the page table built again): the pages written since aren't known.
	u32 *dirty_gen = nullptr;
	const u32 *dirty_now = nullptr;
	u64 watch_lost = 0;
	virtual void arm_watch() {}
	virtual bool run(Cpu &cpu) = 0;
	virtual void code_written(u32 off, u32 len) = 0;   // off: the offset in main RAM
	virtual ~Recompiler() = default;
};

class Cpu
{
public:
	State s{};
	Bus *bus = nullptr;
	// Main RAM (32 MB), for a fast path past the bus: pages 0x0C-0x0F of each 32 MB block below 0xE0000000, the
	// same bytes the bus would reach (the board sets it)
	u8 *ram = nullptr;
	// The board's second RAM (NAOMI 2's 32 MB Elan RAM, pages 0x0A-0x0B of each 32 MB block below 0xE0000000), for
	// the recompiler's store fast path: its bytes, its 4 KB pages' save-state generations, and the generation now
	// (the board sets them; null: no fast path, the bus as before)
	u8 *eram = nullptr;
	u32 *eram_gen = nullptr;
	const u32 *eram_gen_now = nullptr;
	static bool in_ram(u32 a) { u32 p = a >> 24; return p < 0xE0 && (p & 0x1C) == 0x0C; }
	// Lockstep trace: called after every instruction with the reference's PC convention (see sh4.cpp, step)
	void (*trace)(void *ctx, const State &s, u32 pc, u16 op) = nullptr;
	void *trace_ctx = nullptr;
	// Coverage (the recompiler's address map): called before every instruction, delay slots included, with its
	// own address
	void (*on_exec)(void *ctx, u32 pc, u16 op) = nullptr;
	void *on_exec_ctx = nullptr;
	// Memory watch (the recompiler's wait-loop check): called before each integer load and store the interpreter
	// makes, with the value a store will write. (FPU loads and stores don't call it.)
	void (*watch)(void *ctx, u32 addr, u32 size, bool write, u32 value) = nullptr;
	void *watch_ctx = nullptr;

	Recompiler *rec = nullptr;   // when set, run() uses its native code where it has some
	void ram_written(u32 off, u32 len)
	{
		if (rec && (rec->code_pages[(off & 0x1FFFFFF) >> 12] | rec->code_pages[((off + len - 1) & 0x1FFFFFF) >> 12]))
			rec->code_written(off & 0x1FFFFFF, len);
	}
	// The interpreter's own handler for one instruction at pc: its effect, timing and any exception it raises
	// (for the recompiler's native code; never throws)
	void step_handler(u32 pc, u16 op);

	void reset();
	// Runs slices until stop() is called (from a device event at a slice end, or from the board)
	void run();
	void stop();
	bool running() const { return running_; }

	// interrupt controller, for the board
	void setPending(Irq i, bool on);
	void setMasked(Irq i, bool masked);
	void setPriorities(u32 ipra, u32 iprb, u32 iprc);

	u32 sr_full() const { return (s.sr & SR_MASK) | s.t; }
	void set_sr(u32 v);          // with bank switching, like the reference's UpdateSR
	void set_fpscr(u32 v);       // with bank switching and the host FP mode, like UpdateFPSCR
	void host_fp_mode();         // set the host's rounding and denormal mode from FPSCR
	// Save states (naomi2/state_io.h): the registers, and which banks they hold; loaded, the host's FP mode set again
	template <class IO> void state_io(IO &io)
	{
		io.bytes(&s, sizeof s);
		io.pod(old_sr_rb_md);
		io.pod(old_fr);
		if constexpr (IO::loading) host_fp_mode();
	}

private:
	bool running_ = false;
	u32 old_sr_rb_md = 0;        // the bank the r[] array holds: 1 when MD and RB were both set
	u32 old_fr = 0;

	void exec(u16 op);           // one instruction, its timing and its trace record
	void delay_slot();
	int cost(u16 op);
	bool sr_decode();
	void rebuild_irq_table();
	bool take_interrupt();
	void slice_end();
	void exception(u32 epc, u32 evt);
	void op(u16 op);             // the instruction's effect only
	void op_fpu(u16 op);
};

// Timing facts per opcode, as the reference uses them: issue cycles, unit, whether it counts as a memory op,
// whether it is an FPU instruction (FD check). Built once from the instruction table in sh4_decode.cpp.
enum Unit { MT, EX, BR, LS, FE, CO };
struct OpInfo
{
	u8 issue, unit, memop, fp;
	const char *name;
};
const OpInfo &info(u16 op);
// The same facts packed in 4 bytes, for the interpreter's hot path
struct OpTiming { u8 issue, unit, memop, fp; };
extern OpTiming op_timing[0x10000];

// FPU operations (single precision, PR=0) shared by the interpreter and the recompiler's native code, so the two
// give the same bits: n is the instruction's FRn field (FVn for fipr and ftrv), m its FRm field
void fpu_ftrc(State &s, u32 n);
void fpu_fsqrt(State &s, u32 n);
void fpu_fsca(State &s, u32 n);
void fpu_fsrra(State &s, u32 n);
void fpu_fipr(State &s, u32 n);
void fpu_ftrv(State &s, u32 n);
void fpu_fmac(State &s, u32 n, u32 m);

// fsca's values: computed by default; load_fsca_table() reads 32,768 floats (sin of 0 .. pi in 32,768 steps, as the
// hardware gives them) from a file kept outside the repo, for lockstep with the reference.
float fsca_sin(u32 i);
bool load_fsca_table(const char *path);

} // namespace sh4
