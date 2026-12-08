// Holly: the system bus registers (0x005F6800-0x005F7CFF), its interrupt controller (three status words, each
// enabled onto the SH-4's IRL 2, 4 and 6 lines), the PowerVR2 core registers (0x005F8000-0x005F9FFF) and the
// sync pulse generator (SPG) that times video lines and raises the vblank interrupts.
//
// As in the reference: system bus registers are 32-bit (any access size is treated as 32 bits), only registers
// that are set up answer (others read 0 and drop writes), and NAOMI 2's second video chip is the 0x02000000
// mirror, which shares the registers except for a second normal-interrupt status word.
#pragma once
#include "sched.h"
#include "../sh4/sh4.h"

#include <cstdint>
#include <functional>
#include <map>

namespace naomi2 {

using sh4::u8;
using sh4::u16;
using sh4::u32;
using sh4::u64;

// Holly interrupt sources: the word (0 normal, 1 external, 2 error) in bits 8-9, the bit below
enum HollyIrq : u32
{
	H_RENDER_DONE_VD = 0, H_RENDER_DONE_ISP = 1, H_RENDER_DONE = 2, H_VBLANK_IN = 3, H_VBLANK_OUT = 4, H_HBLANK = 5,
	H_OPAQUE = 7, H_OPAQUE_MOD = 8, H_TRANS = 9, H_TRANS_MOD = 10, H_PVR_DMA = 11, H_MAPLE_DMA = 12,
	H_GDROM_DMA = 14, H_SPU_DMA = 15, H_CH2_DMA = 19, H_PUNCHTHRU = 21,
	H_GDROM_CMD = 0x100, H_SPU_IRQ = 0x101, H_EXT_PCI = 0x103,
};

class Holly
{
public:
	Holly(sh4::Cpu &cpu, Scheduler &sched) : cpu(cpu), sched(sched) {}
	void init();
	void reset();

	u32 sb_read(u32 addr);
	void sb_write(u32 addr, u32 v);
	u32 pvr_read(u32 addr);
	void pvr_write(u32 addr, u32 v);

	void raise(HollyIrq i, bool both_clx = false);
	void cancel(HollyIrq i);

	// The SPG: called once at power-on and whenever the video timing registers change
	void spg_sync();
	int spg_line(int remain, int jitter);
	std::function<void()> on_vblank;       // at line 0 (the reference's rend_vblank)
	std::function<void()> on_vblank_out;   // at the vblank-out line (the reference's maple_vblank)
	std::function<bool(u32 off, u32 v)> on_pvr_write;   // the TA's registers; true when handled (not stored)

	u32 pvr[0x8000 / 4] = {};
	u32 istnrm = 0, istnrm1 = 0, istext = 0, isterr = 0;
	u32 iml[3][3] = {};                    // [line 2/4/6][nrm/ext/err]

	// System bus registers not modelled (set up) yet, for the runner's report
	std::map<u32, u64> unmodelled;

	struct SbReg
	{
		bool readable = false, writable = false;
		u32 mask = 0xFFFFFFFF, orv = 0, value = 0;
		std::function<u32(u32 addr)> read;
		std::function<void(u32 addr, u32 v)> write;
	};
	// System bus registers by offset from 0x005F6800 (& 0xFFFF); other modules set up their own (Maple, ...)
	std::map<u32, SbReg> sb;
	SbReg &rw(u32 addr, u32 mask = 0xFFFFFFFF, u32 orv = 0);
	SbReg &ro(u32 addr);
	SbReg &wo(u32 addr, u32 mask = 0xFFFFFFFF);
	u32 &sbv(u32 addr) { return sb[(addr - 0x005F6800) & 0xFFFF].value; }
	// Save states (state_io.h): the registers, the interrupt words, each system bus register's value (by offset: a
	// loaded one not set up here is made, as an access would), the SPG's position
	template <class IO> void state_io(IO &io)
	{
		io.pod(pvr); io.pod(istnrm); io.pod(istnrm1); io.pod(istext); io.pod(isterr); io.pod(iml);
		uint64_t n = sb.size();
		io.pod(n);
		if constexpr (IO::loading)
		{
			if (!io.check(n <= 0x4000)) return;
			for (uint64_t i = 0; i < n; i++) { u32 k = 0, v = 0; io.pod(k); io.pod(v); sb[k].value = v; }
		}
		else
			for (auto &kv : sb) { u32 k = kv.first; io.pod(k); io.pod(kv.second.value); }
		io.pod(line_cycles); io.pod(frame_cycles); io.pod(num_lines); io.pod(cur_line); io.pod(line_clock);
	}

private:
	sh4::Cpu &cpu;
	Scheduler &sched;
	void update_irl();

	// SPG state (the reference's spg.cpp)
	u32 line_cycles = 0, frame_cycles = 0, num_lines = 512, cur_line = 0xFFFFFFFF, line_clock = 0;
	int next_spg_interrupt() const;
	u32 &P(u32 off) { return pvr[(off & 0x7FFF) / 4]; }
};

} // namespace naomi2
