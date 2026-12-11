// The SH-4's on-chip modules at P4 (0xFF000000-0xFFFFFFFF): CCN, UBC, BSC, DMAC, CPG, RTC, INTC, TMU, SCI, SCIF.
//
// Each module is a bank of registers indexed by (address & 0xFF) / 4. As in the reference, a register answers
// only accesses of its own size: any other size reads 0 and drops the write, as does an unaligned access or one
// past the bank's end. Writes are masked (and some OR a value in); a few registers have side effects.
#pragma once
#include "sched.h"
#include "../sh4/sh4.h"

#include <cstdint>
#include <functional>

namespace naomi2 {

using sh4::u8;
using sh4::u16;
using sh4::u32;
using sh4::u64;

struct Reg
{
	u8 size = 0;                 // 0: no register here
	bool readable = false, writable = false;
	u32 mask = 0xFFFFFFFF, orv = 0;
	u32 *value = nullptr;        // storage (the bank's array, or elsewhere)
	std::function<u32()> read;   // replaces plain storage when set
	std::function<void(u32)> write;
};

struct Bank
{
	static constexpr int MAX = 20;
	Reg regs[MAX];
	u32 values[MAX] = {};
	int size = 0;                // number of registers (the reference's bank size)
	void clear() { for (u32 &v : values) v = 0; }
	Reg &rw(u32 off, int bytes, u32 mask = 0xFFFFFFFF, u32 orv = 0);
	Reg &ro(u32 off, int bytes);
	u32 read(u32 addr, int bytes);
	void write(u32 addr, u32 v, int bytes);
	u32 &at(u32 off) { return values[(off & 0xFF) / 4]; }
};

class OnChip
{
public:
	OnChip(sh4::Cpu &cpu, Scheduler &sched) : cpu(cpu), sched(sched) {}
	void init();
	void reset();
	u32 read(u32 addr, int bytes);
	void write(u32 addr, u32 v, int bytes);

	Bank ccn, ubc, bsc, dmac, cpg, rtc, intc, tmu, sci, scif;
	u32 qacr[2] = {};

	// NAOMI: the BSC's port A data register (PDTRA) drives the main board's ID chip
	std::function<u32()> pdtra_read;
	std::function<void(u32)> pdtra_write;

	// for the board: the store-queue target area (QACR0/1 bits 2-4)
	u32 sq_area(int queue) const { return qacr[queue] & 0x1C; }
	// for the recompiler (sh4::Bus::timer_at): a TCNT's value at another point of this slice, if it hasn't underflowed
	bool timer_at(u32 addr, int32_t cycle_counter, u32 &v) const;
	template <class IO> void state_io(IO &io)   // save states (state_io.h): the banks' values and the timers' and SCIF's
	{
		for (Bank *b : {&ccn, &ubc, &bsc, &dmac, &cpg, &rtc, &intc, &tmu, &sci, &scif}) io.pod(b->values);
		io.pod(qacr);
		io.pod(tmu_shift); io.pod(old_mode); io.pod(tmu_mask); io.pod(tmu_base);
		io.pod(scif_frame); io.pod(scif_cycles_per_bit); io.pod(scif_last_read); io.pod(scif_tx); io.pod(scif_transmitting);
	}

private:
	sh4::Cpu &cpu;
	Scheduler &sched;

	// TMU (the reference's form: counters derived from the clock, underflows scheduled)
	u32 tmu_shift[3] = {}, old_mode[3] = {};
	u64 tmu_mask[3] = {};
	int64_t tmu_base[3] = {};
	u64 now() const;
	int64_t tcnt(int ch) const;
	void tcnt_write(int ch, int64_t v);
	void tmu_sched(int ch);
	u32 tmu_reload(int ch, int64_t cur);
	void tmu_update(int ch);
	void tstr_write(u32 v);
	int tmu_event(int ch);

	// SCIF (the reference's SCIFSerialPort with nothing attached: transmitted bytes go nowhere, nothing arrives)
	u32 scif_frame = 10, scif_cycles_per_bit = 200000000 / 6103, scif_last_read = 0, scif_tx = 0;
	bool scif_transmitting = false;
	void scif_baud();
	void scif_irqs();
	void scif_set(u32 bit) { scif_last_read &= ~bit; scif.at(0x10) |= bit; }
	bool scif_tdfe() const;
	void scif_break(bool on);
	int scif_event();
};

} // namespace naomi2
