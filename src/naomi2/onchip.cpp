#include "onchip.h"

#include <algorithm>

namespace naomi2 {

namespace {
constexpr int MAIN_CLOCK = 200000000;
const sh4::Irq tmu_irq[3] = {sh4::TUNI0, sh4::TUNI1, sh4::TUNI2};
} // namespace

// ---------------------------------------------------------------------------------------------------------------
// A register bank

Reg &Bank::rw(u32 off, int bytes, u32 mask, u32 orv)
{
	Reg &r = regs[off / 4];
	r.size = bytes;
	r.readable = r.writable = true;
	r.mask = mask;
	r.orv = orv;
	r.value = &values[off / 4];
	return r;
}

Reg &Bank::ro(u32 off, int bytes)
{
	Reg &r = regs[off / 4];
	r.size = bytes;
	r.readable = true;
	r.value = &values[off / 4];
	return r;
}

u32 Bank::read(u32 addr, int bytes)
{
	u32 i = (addr & 0xFF) / 4;
	if ((int)i >= size || (addr & 3))
		return 0;
	Reg &r = regs[i];
	if (!r.readable || r.size != bytes)
		return 0;
	u32 v = r.read ? r.read() : *r.value;
	return bytes == 1 ? (u8)v : bytes == 2 ? (u16)v : v;
}

void Bank::write(u32 addr, u32 v, int bytes)
{
	u32 i = (addr & 0xFF) / 4;
	if ((int)i >= size || (addr & 3))
		return;
	Reg &r = regs[i];
	if (r.size != bytes)
		return;
	v = bytes == 1 ? (u8)v : bytes == 2 ? (u16)v : v;
	if (r.write)
		r.write(v);
	else if (r.writable)
		*r.value = (v & r.mask) | r.orv;
}

// ---------------------------------------------------------------------------------------------------------------
// Setup: registers, sizes and write masks as the reference has them (SH7750 manual, section 4 of each module)

void OnChip::init()
{
	// CCN: 0xFF000000
	ccn.size = 18;
	ccn.rw(0x00, 4, 0xFFFFFCFF);                      // PTEH (ASID changes matter only with the MMU on)
	ccn.rw(0x04, 4, 0x1FFFFDFF);                      // PTEL
	ccn.rw(0x08, 4);                                  // TTB
	ccn.rw(0x0C, 4);                                  // TEA
	ccn.rw(0x10, 4, 0xFCFCFF05).write = [this](u32 v) {
		// MMUCR: TI (bit 2) flushes the TLB and reads back 0; VF4 never turns the MMU on (step 0)
		ccn.at(0x10) = v & 0xFCFCFF05 & ~4u;
	};
	ccn.rw(0x14, 1);                                  // BASRA
	ccn.rw(0x18, 1);                                  // BASRB
	ccn.rw(0x1C, 4).write = [this](u32 v) {
		// CCR: the invalidate bits (ICI 11, OCI 3) act and read back 0; no cache model, as the reference
		ccn.at(0x1C) = v & 0x89AF & ~0x0808u;
	};
	{
		Reg &tra = ccn.rw(0x20, 4, 0x3FC);
		tra.read = [this] { return cpu.s.tra; };
		tra.write = [this](u32 v) { cpu.s.tra = v & 0x3FC; };
		Reg &exp = ccn.rw(0x24, 4, 0xFFF);
		exp.read = [this] { return cpu.s.expevt; };
		exp.write = [this](u32 v) { cpu.s.expevt = v & 0xFFF; };
		Reg &intv = ccn.rw(0x28, 4, 0xFFF);
		intv.read = [this] { return cpu.s.intevt; };
		intv.write = [this](u32 v) { cpu.s.intevt = v & 0xFFF; };
	}
	ccn.ro(0x30, 4).read = [] { return 0x040205C1u; };   // CPU version (undocumented): a real SH7091's value
	ccn.rw(0x34, 4, 0xF);                             // PTEA
	ccn.rw(0x38, 4).write = [this](u32 v) { qacr[0] = v & 0x1C; };
	ccn.regs[0x38 / 4].read = [this] { return qacr[0]; };
	ccn.rw(0x3C, 4).write = [this](u32 v) { qacr[1] = v & 0x1C; };
	ccn.regs[0x3C / 4].read = [this] { return qacr[1]; };
	ccn.ro(0x44, 4).read = [] { return 0u; };          // PRR (undocumented)

	// UBC: 0xFF200000
	ubc.size = 9;
	ubc.rw(0x00, 4);
	ubc.rw(0x04, 1, 0x0F);
	ubc.rw(0x08, 2, 0x007F);
	ubc.rw(0x0C, 4);
	ubc.rw(0x10, 1, 0x0F);
	ubc.rw(0x14, 2, 0x007F);
	ubc.rw(0x18, 4);
	ubc.rw(0x1C, 4);
	ubc.rw(0x20, 2, 0xC4C9);

	// BSC: 0xFF800000
	bsc.size = 19;
	bsc.rw(0x00, 4, 0x033EFFFD);                      // BCR1
	bsc.rw(0x04, 2, 0x3FFD);                          // BCR2
	bsc.rw(0x08, 4, 0x77777777);                      // WCR1
	bsc.rw(0x0C, 4, 0xFFFEEFFF);                      // WCR2
	bsc.rw(0x10, 4, 0x07777777);                      // WCR3
	bsc.rw(0x14, 4, 0xF8BBFFFF);                      // MCR
	bsc.rw(0x18, 2);                                  // PCR
	bsc.rw(0x1C, 2, 0x00FF);                          // RTCSR
	bsc.rw(0x20, 2, 0x00FF);                          // RTCNT
	bsc.rw(0x24, 2, 0x00FF);                          // RTCOR
	bsc.ro(0x28, 2);                                  // RFCR: Reference: reads 17 (set at reset), never counts
	bsc.rw(0x2C, 4);                                  // PCTRA (the BIOS's 16-bit writes are dropped)
	{
		Reg &pdtra = bsc.rw(0x30, 2);                     // PDTRA: on NAOMI, the main board's ID chip
		pdtra.read = [this] { return pdtra_read ? pdtra_read() : bsc.at(0x30); };
		pdtra.write = [this](u32 v) { bsc.at(0x30) = v; if (pdtra_write) pdtra_write(v); };
	}
	bsc.rw(0x40, 4, 0x000000FF);                      // PCTRB
	bsc.rw(0x44, 2, 0x000F);                          // PDTRB
	bsc.rw(0x48, 2);                                  // GPIOIC

	// DMAC: 0xFFA00000 (plain storage for now; the boot has not reached it)
	dmac.size = 17;
	for (u32 off = 0; off < 0x40; off += 4)
		dmac.rw(off, 4);
	dmac.rw(0x40, 4);

	// CPG: 0xFFC00000
	cpg.size = 5;
	cpg.rw(0x00, 2, 0x0FFF);                          // FRQCR
	cpg.rw(0x04, 1);                                  // STBCR
	cpg.rw(0x08, 1);                                  // WTCNT (Reference: the 0x5A key is not checked)
	cpg.rw(0x0C, 2, 0x00FF);                          // WTCSR
	cpg.rw(0x10, 1, 0x80);                            // STBCR2

	// RTC: 0xFFC80000
	rtc.size = 16;
	rtc.ro(0x00, 1);                                  // R64CNT
	rtc.rw(0x04, 1, 0x7F);
	rtc.rw(0x08, 1, 0x7F);
	rtc.rw(0x0C, 1, 0x3F);
	rtc.rw(0x10, 1, 0x07);
	rtc.rw(0x14, 1, 0x3F);
	rtc.rw(0x18, 1, 0x1F);
	rtc.rw(0x1C, 2);
	rtc.rw(0x20, 1);
	rtc.rw(0x24, 1);
	rtc.rw(0x28, 1, 0xBF);
	rtc.rw(0x2C, 1, 0x87);
	rtc.rw(0x30, 1, 0xBF);
	rtc.rw(0x34, 1, 0x9F);
	rtc.rw(0x38, 1, 0x99);
	rtc.rw(0x3C, 1);

	// INTC: 0xFFD00000
	intc.size = 5;
	intc.rw(0x00, 2, 0x4380);                         // ICR
	for (u32 off = 0x04; off <= 0x0C; off += 4)
	{
		Reg &r = intc.ro(off, 2);
		r.write = [this, off](u32 v) {
			if (intc.at(off) != v)
			{
				intc.at(off) = v;
				cpu.setPriorities(intc.at(0x04), intc.at(0x08), intc.at(0x0C));
			}
		};
	}
	intc.ro(0x10, 2).read = [] { return 0u; };          // IPRD

	// TMU: 0xFFD80000
	tmu.size = 12;
	tmu.rw(0x00, 1, 1);                               // TOCR
	tmu.ro(0x04, 1).write = [this](u32 v) { tstr_write(v); };
	for (int ch = 0; ch < 3; ch++)
	{
		u32 base = 0x08 + ch * 12;
		tmu.rw(base, 4);                              // TCOR
		Reg &cnt = tmu.ro(base + 4, 4);               // TCNT
		cnt.read = [this, ch] {
			int64_t v = tcnt(ch);
			return v < 0 ? tmu_reload(ch, v) : (u32)v;
		};
		cnt.write = [this, ch](u32 v) { tcnt_write(ch, v); };
		Reg &tcr = tmu.ro(base + 8, 2);               // TCR
		tcr.write = [this, ch](u32 v) {
			tmu.at(0x10 + ch * 12) = v & (ch == 2 ? 0x03FF : 0x013F);
			tmu_update(ch);
		};
	}
	tmu.ro(0x2C, 4).read = [] { return 0u; };           // TCPR2 (unused)
	tmu.regs[0x2C / 4].write = [](u32) {};
	for (int ch = 0; ch < 3; ch++)
		sched.set_callback((Slot)(S_TMU0 + ch), [this, ch](int, int) { return tmu_event(ch); });

	// SCI: 0xFFE00000 (plain registers)
	sci.size = 8;
	sci.rw(0x00, 1); sci.rw(0x04, 1); sci.rw(0x08, 1); sci.rw(0x0C, 1);
	sci.rw(0x10, 1, 0xF9);
	sci.ro(0x14, 1);
	sci.rw(0x18, 1, 0x8F);

	// SCIF: 0xFFE80000
	scif.size = 10;
	scif.ro(0x00, 2).write = [this](u32 v) { scif.at(0x00) = v & 0x7B; scif_baud(); };          // SCSMR2
	scif.ro(0x04, 1).write = [this](u32 v) { scif.at(0x04) = v; scif_baud(); };                 // SCBRR2
	scif.rw(0x08, 2).write = [this](u32 v) {                                                    // SCSCR2
		scif.at(0x08) = v & 0xFA;
		if (!(v & 0x20))                                    // TE clear: transmission ended
		{
			scif_set(0x40);
			u32 sptr = scif.at(0x20);
			scif_break((sptr & 2) && !(sptr & 1));
		}
		else
			scif_break(false);
		scif_irqs();
	};
	{
		Reg &tdr = scif.rw(0x0C, 1);                                                             // SCFTDR2 (write only)
		tdr.readable = false;
		tdr.write = [this](u32) {
			u32 fcr = scif.at(0x18);
			if (fcr & 4)
				return;                                     // TFRST
			if (scif_tx == 0 && !scif_transmitting && (scif.at(0x08) & 0x20))
			{
				scif_transmitting = true;
				sched.request(S_SCIF, (int)(scif_frame * scif_cycles_per_bit));
				scif_set(0x20);                             // TDFE: straight into the shift register
				scif_irqs();
			}
			else if (scif_tx < 16)
				scif_tx++;
		};
	}
	Reg &fsr = scif.rw(0x10, 2);                                                                 // SCFSR2
	fsr.read = [this] { scif_last_read = scif.at(0x10); return scif.at(0x10); };
	fsr.write = [this](u32 v) {
		// a bit clears only if it was read as 1 first; TDFE stays while the FIFO is at its trigger level
		v = v | ~0x00F3u | ~scif_last_read;
		if (scif_tdfe())
			v |= 0x20;
		scif.at(0x10) &= v;
		scif_last_read &= v;
		scif_irqs();
	};
	scif.ro(0x14, 1).read = [] { return 0u; };                                                   // SCFRDR2: empty
	scif.rw(0x18, 2).write = [this](u32 v) {                                                    // SCFCR2
		if ((scif.at(0x18) & 4) && !(v & 4))
		{
			scif_set(0x40);
			scif_set(0x20);
			scif_irqs();
		}
		scif.at(0x18) = v & 0xFF;
		if (v & 4)
		{
			scif_tx = 0;
			sched.request(S_SCIF, -1);
			scif_transmitting = false;
		}
	};
	scif.ro(0x1C, 2).read = [this] { return scif_tx << 8; };                                     // SCFDR2
	Reg &sptr = scif.rw(0x20, 2);                                                                // SCSPTR2
	sptr.read = [this] { return scif.at(0x20) & ~0x10u; };     // CTS active (low)
	sptr.write = [this](u32 v) {
		scif.at(0x20) = v & 0xF3;
		if (v & 2)
			scif_break(!(v & 1) && !(scif.at(0x08) & 0x20));
		else
			scif_break(false);
	};
	scif.rw(0x24, 2, 1);                                                                         // SCLSR2
	sched.set_callback(S_SCIF, [this](int, int) { return scif_event(); });
	sched.set_callback(S_SCIF_BREAK, [](int, int) { return 0; });
}

void OnChip::scif_baud()
{
	u32 smr = scif.at(0x00);
	scif_frame = 1 + 8 - ((smr >> 6) & 1) + ((smr >> 5) & 1) + 1 + ((smr >> 3) & 1);
	int bauds = 200000000 / 4 / (scif.at(0x04) + 1) / 32 / (1 << ((smr & 3) * 2));
	scif_cycles_per_bit = 200000000 / bauds;
	sched.request(S_SCIF, (int)(scif_frame * scif_cycles_per_bit));
}

bool OnChip::scif_tdfe() const
{
	return (int)scif_tx <= 1 << (3 - ((scif.values[0x18 / 4] >> 4) & 3));
}

void OnChip::scif_irqs()
{
	u32 fsr = scif.at(0x10), scr = scif.at(0x08);
	cpu.setPending(sh4::SCIF_TXI, fsr & 0x20);
	cpu.setMasked(sh4::SCIF_TXI, !(scr & 0x80));
	cpu.setPending(sh4::SCIF_RXI, fsr & 0x03);
	cpu.setMasked(sh4::SCIF_RXI, !(scr & 0x40));
	cpu.setPending(sh4::SCIF_BRI, fsr & 0x10);
	cpu.setMasked(sh4::SCIF_BRI, !(scr & 0x48));
	cpu.setPending(sh4::SCIF_ERI, fsr & 0x8C);
	cpu.setMasked(sh4::SCIF_ERI, !(scr & 0x48));
}

void OnChip::scif_break(bool on)
{
	if (on)
	{
		if (!sched.scheduled(S_SCIF_BREAK))
			sched.request(S_SCIF_BREAK, (int)(scif_cycles_per_bit * scif_frame));
	}
	else if (sched.scheduled(S_SCIF_BREAK))
		sched.request(S_SCIF_BREAK, -1);
}

// A frame time has passed: the next byte leaves the FIFO, or transmission ends
int OnChip::scif_event()
{
	if (!scif_transmitting || (scif.at(0x18) & 4))
		return 0;
	if (scif_tx == 0)
	{
		scif_set(0x40);                                     // TEND
		scif_transmitting = false;
		return 0;
	}
	scif_tx--;
	if (scif_tdfe())
	{
		scif_set(0x20);
		scif_irqs();
	}
	return (int)(scif_frame * scif_cycles_per_bit);
}

void OnChip::reset()
{
	// in the reference's order: BSC, CCN, CPG, DMAC, INTC, RTC, SCIF, SCI, TMU, UBC
	bsc.clear();
	bsc.at(0x04) = 0x3FFC;
	bsc.at(0x08) = 0x77777777;
	bsc.at(0x0C) = 0xFFFEEFFF;
	bsc.at(0x10) = 0x07777777;
	bsc.at(0x28) = 17;
	ccn.clear();
	qacr[0] = qacr[1] = 0;
	cpg.clear();
	dmac.clear();
	intc.clear();          // the CPU's interrupt controller was reset with it (Cpu::reset)
	rtc.clear();
	rtc.at(0x3C) = 9;      // RCR2
	scif.clear();
	scif.at(0x04) = 0xFF;                       // SCBRR2
	scif.at(0x10) = 0x60;                       // SCFSR2: TEND, TDFE
	sched.request(S_SCIF_BREAK, -1);
	scif_transmitting = false;
	scif_last_read = 0;
	scif_tx = 0;
	scif_baud();
	sci.clear();
	sci.at(0x04) = 0xFF;
	sci.at(0x0C) = 0xFF;
	sci.at(0x10) = 0x84;
	tmu.clear();
	for (int ch = 0; ch < 3; ch++)
	{
		tmu_shift[ch] = 0;
		tmu_mask[ch] = 0;
		old_mode[ch] = 0xFFFFFFFF;
		tmu_base[ch] = 0;
		tmu.at(0x08 + ch * 12) = 0xFFFFFFFF;
	}
	for (int ch = 0; ch < 3; ch++)
		tmu_update(ch);
	tstr_write(0);
	for (int ch = 0; ch < 3; ch++)
		tcnt_write(ch, 0xFFFFFFFF);
	ubc.clear();
}

// ---------------------------------------------------------------------------------------------------------------
// TMU

// The cycle now, inside the slice (the reference's sh4_sched_now64() + 448 - cycle_counter)
u64 OnChip::now() const
{
	return sched.now64() + Scheduler::SLICE - (int64_t)cpu.s.cycle_counter;
}

int64_t OnChip::tcnt(int ch) const
{
	return tmu_base[ch] - (int64_t)((now() >> tmu_shift[ch]) & tmu_mask[ch]);
}

bool OnChip::timer_at(u32 addr, int32_t cycle_counter, u32 &v) const
{
	for (int ch = 0; ch < 3; ch++)
		if (addr == 0xFFD8000Cu + ch * 12u)
		{
			const u64 at = sched.now64() + Scheduler::SLICE - (int64_t)cycle_counter;   // (as now(), at that count)
			const int64_t c = tmu_base[ch] - (int64_t)((at >> tmu_shift[ch]) & tmu_mask[ch]);
			if (c < 0) return false;
			v = (u32)c;
			return true;
		}
	return false;
}

void OnChip::tcnt_write(int ch, int64_t v)
{
	tmu_base[ch] = v + (int64_t)((now() >> tmu_shift[ch]) & tmu_mask[ch]);
	tmu_sched(ch);
}

void OnChip::tmu_sched(int ch)
{
	if (tmu_mask[ch])
	{
		int64_t cnt = tcnt(ch);
		u32 cycles = (u32)std::clamp<int64_t>(cnt << tmu_shift[ch], 0, MAIN_CLOCK);
		sched.request((Slot)(S_TMU0 + ch), (int)cycles);
	}
	else
		sched.request((Slot)(S_TMU0 + ch), -1);
}

u32 OnChip::tmu_reload(int ch, int64_t cur)
{
	tmu.at(0x10 + ch * 12) |= 0x100;                 // UNF
	cpu.setPending(tmu_irq[ch], true);
	u32 tcor = tmu.at(0x08 + ch * 12);
	cur = std::max<int64_t>((int64_t)tcor + cur, 0);
	tcnt_write(ch, cur);
	return (u32)cur;
}

void OnChip::tmu_update(int ch)
{
	u32 tcr = tmu.at(0x10 + ch * 12);
	cpu.setPending(tmu_irq[ch], tcr & 0x100);
	cpu.setMasked(tmu_irq[ch], !(tcr & 0x20));      // UNIE
	if (old_mode[ch] == (tcr & 7))
		return;
	old_mode[ch] = tcr & 7;
	int64_t cnt = tcnt(ch);
	static const u32 shift[8] = {2, 4, 6, 8, 10, 0, 0, 0};
	// Reference: modes 5-7 keep the previous shift (they log and fall through)
	if ((tcr & 7) < 5)
		tmu_shift[ch] = shift[tcr & 7];
	tmu_shift[ch] += 2;                               // the peripheral clock is a quarter of the CPU's
	tcnt_write(ch, cnt);
}

void OnChip::tstr_write(u32 v)
{
	tmu.at(0x04) = v & 7;
	for (int ch = 0; ch < 3; ch++)
	{
		int64_t cnt = tcnt(ch);
		tmu_mask[ch] = (v & (1 << ch)) ? ~0ull : 0;
		tcnt_write(ch, cnt);
	}
}

int OnChip::tmu_event(int ch)
{
	if (tmu_mask[ch])
	{
		int64_t cnt = tcnt(ch);
		if (cnt < 0)
			tmu_reload(ch, cnt);
		else
			tcnt_write(ch, cnt);
	}
	return 0;
}

// ---------------------------------------------------------------------------------------------------------------
// Decoding P4

u32 OnChip::read(u32 addr, int bytes)
{
	// Reference: INTEVT and DMAC CHCR2 answer every access size
	if (addr == 0xFF000028)
		return cpu.s.intevt;
	if (addr == 0xFFA0002C)
		return dmac.at(0x2C);
	switch ((addr & 0x1FFFFFFF) >> 16)
	{
	case 0x1F00: return ccn.read(addr, bytes);
	case 0x1F20: return ubc.read(addr, bytes);
	case 0x1F80: return bsc.read(addr, bytes);
	case 0x1FA0: return dmac.read(addr, bytes);
	case 0x1FC0: return cpg.read(addr, bytes);
	case 0x1FC8: return rtc.read(addr, bytes);
	case 0x1FD0: return intc.read(addr, bytes);
	case 0x1FD8: return tmu.read(addr, bytes);
	case 0x1FE0: return sci.read(addr, bytes);
	case 0x1FE8: return scif.read(addr, bytes);
	}
	return 0;   // SDMR2/3 (write-only), UDI, unmapped
}

void OnChip::write(u32 addr, u32 v, int bytes)
{
	// Reference: QACR0/1 take every access size
	if (addr == 0xFF000038) { qacr[0] = v & 0x1C; return; }
	if (addr == 0xFF00003C) { qacr[1] = v & 0x1C; return; }
	switch ((addr & 0x1FFFFFFF) >> 16)
	{
	case 0x1F00: ccn.write(addr, v, bytes); return;
	case 0x1F20: ubc.write(addr, v, bytes); return;
	case 0x1F80: bsc.write(addr, v, bytes); return;
	case 0x1FA0: dmac.write(addr, v, bytes); return;
	case 0x1FC0: cpg.write(addr, v, bytes); return;
	case 0x1FC8: rtc.write(addr, v, bytes); return;
	case 0x1FD0: intc.write(addr, v, bytes); return;
	case 0x1FD8: tmu.write(addr, v, bytes); return;
	case 0x1FE0: sci.write(addr, v, bytes); return;
	case 0x1FE8: scif.write(addr, v, bytes); return;
	}
}

} // namespace naomi2
