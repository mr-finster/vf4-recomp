#include "holly.h"

#include <algorithm>

namespace naomi2 {

namespace {
constexpr u32 SB_BASE = 0x005F6800;
constexpr int MAIN_CLOCK = 200000000;
constexpr int PIXEL_CLOCK = 27000000;

// PowerVR2 core register offsets
enum : u32
{
	ID = 0x00, REVISION = 0x04, SOFTRESET = 0x08, STARTRENDER = 0x14, FB_R_CTRL = 0x44, SPG_HBLANK_INT = 0xC8,
	SPG_VBLANK_INT = 0xCC, SPG_CONTROL = 0xD0, SPG_HBLANK = 0xD4, SPG_LOAD = 0xD8, SPG_VBLANK = 0xDC,
	SPG_WIDTH = 0xE0, VO_CONTROL = 0xE8, VO_STARTX = 0xEC, VO_STARTY = 0xF0, SCALER_CTL = 0xF4,
	SPG_STATUS = 0x10C, FB_BURSTCTRL = 0x110, PT_ALPHA_REF = 0x11C, TA_LIST_CONT = 0x160,
	FPU_PARAM_CFG = 0x7C, HALF_OFFSET = 0x80, ISP_FEED_CFG = 0x98, SDRAM_REFRESH = 0xA0, SDRAM_ARB_CFG = 0xA4,
	SDRAM_CFG = 0xA8,
};
inline u32 lo10(u32 v) { return v & 0x3FF; }
inline u32 hi10(u32 v) { return (v >> 16) & 0x3FF; }
} // namespace

// ---------------------------------------------------------------------------------------------------------------
// System bus registers

Holly::SbReg &Holly::rw(u32 addr, u32 mask, u32 orv)
{
	SbReg &r = sb[addr - SB_BASE];
	r.readable = r.writable = true;
	r.mask = mask;
	r.orv = orv;
	return r;
}
Holly::SbReg &Holly::ro(u32 addr) { SbReg &r = sb[addr - SB_BASE]; r.readable = true; return r; }
Holly::SbReg &Holly::wo(u32 addr, u32 mask) { SbReg &r = sb[addr - SB_BASE]; r.writable = true; r.mask = mask; return r; }

void Holly::init()
{
	// As the reference sets them up (sb.cpp, HollyRegisters::init): masks and OR values
	rw(0x005F6800, 0x03FFFFE0, 0x10000000);   // C2DSTAT
	rw(0x005F6804, 0x00FFFFE0);               // C2DLEN
	rw(0x005F6810, 0x07FFFFE0, 0x08000000);   // SDSTAW
	rw(0x005F6814, 0x07FFFFE0, 0x08000000);   // SDBAAW
	rw(0x005F6818, 1);                        // SDWLT
	rw(0x005F681C, 1);                        // SDLAS
	ro(0x005F6860);                           // SDDIV
	rw(0x005F6840, 1);                        // DBREQM
	rw(0x005F6844, 0x1F);                     // BAVLWC
	rw(0x005F6848, 0xF);                      // C2DPRYC
	rw(0x005F684C, 3);                        // C2DMAXL
	ro(0x005F6880);                           // TFREM
	rw(0x005F6884, 1);                        // LMMODE0
	rw(0x005F6888, 1);                        // LMMODE1
	ro(0x005F688C).read = [](u32) { return 0u; };   // FFST
	wo(0x005F6890).write = [](u32, u32) {};   // SFRES (0x7611 would reset; never seen)
	ro(0x005F689C);                           // SBREV
	rw(0x005F68A0, 0x80000000);               // RBSPLT
	rw(0x005F6940, 0x003FFFFF);               // PDTNRM
	rw(0x005F6944, 0xF);                      // PDTEXT
	rw(0x005F6950, 0x003FFFFF);               // G2DTNRM
	rw(0x005F6954, 0xF);                      // G2DTEXT
	rw(0x005F6C04, 0x1FFFFFE0);               // MDSTAR
	rw(0x005F6C10, 1);                        // MDTSEL
	rw(0x005F6C80, 0xFFFF130F);               // MSYS
	ro(0x005F6C84);                           // MST
	rw(0x005F6CE8, 1);                        // MMSEL
	ro(0x005F6CF4); ro(0x005F6CF8); ro(0x005F6CFC);
	rw(0x005F7404, 0x1FFFFFE0);               // GDSTAR
	rw(0x005F7408, 0x01FFFFFF);               // GDLEN
	rw(0x005F740C, 1);                        // GDDIR
	for (u32 a : {0x005F7480u, 0x005F7484u, 0x005F7488u, 0x005F748Cu, 0x005F7490u, 0x005F7494u, 0x005F74A0u,
	              0x005F74A4u, 0x005F74B4u, 0x005F74B8u})
		wo(a);
	rw(0x005F74B0);                           // G1SYSM
	ro(0x005F74F4); ro(0x005F74F8);
	rw(0x005F7800, 0x1FFFFFE0);               // ADSTAG
	rw(0x005F7804, 0x1FFFFFE0);               // ADSTAR
	for (u32 base : {0x005F7800u, 0x005F7820u, 0x005F7840u, 0x005F7860u})   // AICA, EXT1, EXT2, DEV DMA
	{
		rw(base + 0x08, 0x81FFFFE0);          // LEN
		rw(base + 0x0C, 1);                   // DIR
		rw(base + 0x10, 7);                   // TSEL
		rw(base + 0x14, 1);                   // EN
		ro(base + 0x1C).write = [this, base](u32, u32 v) { sbv(base + 0x1C) = (sbv(base + 0x1C) & ~1u) | (v & 1); };
		sb[base + 0x1C - SB_BASE].writable = true;
	}
	ro(0x005F7880);                           // G2ID
	rw(0x005F7890); rw(0x005F7894);
	rw(0x005F7898, 8); rw(0x005F789C, 8);
	for (u32 a = 0x005F78C0; a <= 0x005F78F8; a += 4)
		if ((a & 0xF) != 0xC)
			ro(a);
	rw(0x005F7C00, 0x1FFFFFE0);               // PDSTAP
	rw(0x005F7C04, 0x1FFFFFE0);               // PDSTAR
	rw(0x005F7C08, 0x00FFFFE0);               // PDLEN
	rw(0x005F7C0C, 1); rw(0x005F7C10, 1); rw(0x005F7C14, 1);
	wo(0x005F7C80);                           // PDAPRO
	ro(0x005F7CF0); ro(0x005F7CF4); ro(0x005F7CF8);
	wo(0x005F74E4).write = [](u32, u32) {};   // GD-ROM unlock code
	for (u32 a : {0x005F68A4u, 0x005F68ACu, 0x005F78A0u, 0x005F78A4u, 0x005F78A8u, 0x005F78ACu, 0x005F78B0u,
	              0x005F78B4u, 0x005F78B8u})
		wo(a).write = [](u32, u32) {};

	// The interrupt controller (holly_intc.cpp)
	SbReg &ist = rw(0x005F6900);
	ist.read = [this](u32 addr) {
		u32 v = ((addr & 0x02000000) ? istnrm1 : istnrm) & 0x3FFFFFFF;
		if (istext) v |= 0x40000000;
		if (isterr) v |= 0x80000000;
		return v;
	};
	ist.write = [this](u32 addr, u32 v) {
		if (addr & 0x02000000) istnrm1 &= ~v; else istnrm &= ~v;   // writing 1 clears
		update_irl();
	};
	SbReg &ext = rw(0x005F6904);
	ext.read = [this](u32) { return istext; };
	ext.write = [](u32, u32) {};               // cleared only by the source
	SbReg &err = rw(0x005F6908);
	err.read = [this](u32) { return isterr; };
	err.write = [this](u32, u32 v) { isterr &= ~v; update_irl(); };
	for (int line = 0; line < 3; line++)
		for (int w = 0; w < 3; w++)
		{
			SbReg &m = rw(0x005F6910 + line * 0x10 + w * 4);
			m.read = [this, line, w](u32) { return iml[line][w]; };
			m.write = [this, line, w](u32 addr, u32 v) {
				if (addr & 0x02000000)
					return;                    // NAOMI 2: the second chip's settings are ignored
				iml[line][w] = v;
				update_irl();
			};
		}
}

void Holly::reset()
{
	for (auto &kv : sb)
		kv.second.value = 0;
	sbv(0x005F689C) = 0xB;                    // SBREV
	sbv(0x005F7880) = 0x12;                   // G2ID
	sbv(0x005F74B0) = 1;                      // G1SYSM
	sbv(0x005F6880) = 8;                      // TFREM
	sbv(0x005F7C80) = 0x7F00;                 // PDAPRO
	sbv(0x005F74B8) = 0x7F00;                 // GDAPRO
	istnrm = istnrm1 = istext = isterr = 0;
	for (auto &l : iml) for (u32 &v : l) v = 0;
	update_irl();

	// PowerVR2 registers (pvr_regs.cpp, Regs_Reset)
	std::fill(std::begin(pvr), std::end(pvr), 0);
	P(ID) = 0x17FD11DB;
	P(REVISION) = 0x11;
	P(SOFTRESET) = 7;
	P(SPG_HBLANK_INT) = 0x031D0000;
	P(SPG_VBLANK_INT) = 0x00150104;
	P(FPU_PARAM_CFG) = 0x0007DF77;
	P(HALF_OFFSET) = 7;
	P(ISP_FEED_CFG) = 0x00402000;
	P(SDRAM_REFRESH) = 0x20;
	P(SDRAM_ARB_CFG) = 0x1F;
	P(SDRAM_CFG) = 0x15F28997;
	P(SPG_HBLANK) = 0x007E0345;
	P(SPG_LOAD) = 0x01060359;
	P(SPG_VBLANK) = 0x01500104;
	P(SPG_WIDTH) = 0x07F1933F;
	P(VO_CONTROL) = 0x108;
	P(VO_STARTX) = 0x9D;
	P(VO_STARTY) = 0x00150015;
	P(SCALER_CTL) = 0x400;
	P(FB_BURSTCTRL) = 0x00090639;
	P(PT_ALPHA_REF) = 0xFF;
}

u32 Holly::sb_read(u32 addr)
{
	u32 off = (addr - SB_BASE) & 0xFFFF;
	auto it = sb.find(off & ~3u);
	if (it == sb.end() || (off & 3) || !it->second.readable)
	{
		unmodelled[0x005F6800 + off]++;
		return 0;
	}
	SbReg &r = it->second;
	return r.read ? r.read(addr) : r.value;
}

void Holly::sb_write(u32 addr, u32 v)
{
	u32 off = (addr - SB_BASE) & 0xFFFF;
	auto it = sb.find(off & ~3u);
	if (it == sb.end() || (off & 3) || !it->second.writable)
	{
		unmodelled[0x005F6800 + off]++;
		return;
	}
	SbReg &r = it->second;
	if (r.write) r.write(addr, v);
	else r.value = (v & r.mask) | r.orv;
}

// ---------------------------------------------------------------------------------------------------------------
// Interrupts: each status word is enabled onto IRL 13 (level 2), 11 (level 4) and 9 (level 6)

void Holly::update_irl()
{
	static const sh4::Irq irl[3] = {sh4::IRL_13, sh4::IRL_11, sh4::IRL_9};
	for (int line = 0; line < 3; line++)
	{
		bool on = (istnrm & iml[line][0]) || (istext & iml[line][1]) || (isterr & iml[line][2]) ||
		          (istnrm1 & iml[line][0]);
		cpu.setPending(irl[line], on);
	}
}

void Holly::raise(HollyIrq i, bool both_clx)
{
	u32 bit = 1u << (i & 0xFF);
	switch (i >> 8)
	{
	case 0: istnrm |= bit; if (both_clx) istnrm1 |= bit; break;
	case 1: istext |= bit; break;
	case 2: isterr |= bit; break;
	}
	update_irl();
}

void Holly::cancel(HollyIrq i)
{
	u32 bit = 1u << (i & 0xFF);
	switch (i >> 8)
	{
	case 0: istnrm &= ~bit; break;
	case 1: istext &= ~bit; break;
	case 2: isterr &= ~bit; break;
	}
	update_irl();
}

// ---------------------------------------------------------------------------------------------------------------
// PowerVR2 core registers: 32-bit only (the board drops other sizes)

u32 Holly::pvr_read(u32 addr)
{
	return P(addr);
}

void Holly::pvr_write(u32 addr, u32 v)
{
	u32 off = addr & 0x7FFF;
	switch (off)
	{
	case ID: case REVISION: case 0x150:   // read only (0x150: TA_YUV_TEX_CNT)
		return;
	}
	if (on_pvr_write && on_pvr_write(off, v))
		return;
	switch (off)
	{
	case SPG_CONTROL: case SPG_LOAD:
		if (P(off) != v) { P(off) = v; spg_sync(); }
		return;
	case FB_R_CTRL:
	{
		bool changed = (P(off) ^ v) & (1u << 23);
		P(off) = v;
		if (changed) spg_sync();
		return;
	}
	case SPG_HBLANK_INT:
		v &= 0x03FF33FF;
		if (v != P(off)) { P(off) = v; sched.request(S_SPG, next_spg_interrupt()); }
		return;
	}
	// Not yet modelled: the frame buffer and YUV registers. They are stored; their side effects come with the
	// video (step 4).
	P(off) = v;
}

// ---------------------------------------------------------------------------------------------------------------
// The SPG (spg.cpp): video lines at the pixel clock, events only at lines where something happens

void Holly::spg_sync()
{
	u32 pixel_clock = PIXEL_CLOCK / ((P(FB_R_CTRL) >> 23) & 1 ? 1 : 2);
	num_lines = hi10(P(SPG_LOAD)) + 1;
	line_cycles = (u32)((u64)MAIN_CLOCK * (u64)(lo10(P(SPG_LOAD)) + 1) / (u64)pixel_clock);
	if ((P(SPG_CONTROL) >> 4) & 1)            // interlace
		line_cycles /= 2;
	frame_cycles = num_lines * line_cycles;
	cur_line = 0;
	line_clock = 0;
	sched.request(S_SPG, (int)line_cycles);
}

int Holly::next_spg_interrupt() const
{
	u32 hint = pvr[SPG_HBLANK_INT / 4], vint = pvr[SPG_VBLANK_INT / 4], vbl = pvr[SPG_VBLANK / 4];
	u32 mode = (hint >> 12) & 3;
	if (mode == 2)
		return (int)line_cycles;
	u32 min_line = cur_line + 1;
	u32 best = num_lines;
	for (u32 l : {lo10(vint), hi10(vint), lo10(vbl), hi10(vbl)})
		if (min_line <= l) best = std::min(best, l);
	if (mode == 0 && min_line <= lo10(hint))
		best = std::min(best, lo10(hint));
	best = std::max(best, min_line);
	return (int)((best - cur_line) * line_cycles);
}

int Holly::spg_line(int remain, int jitter)
{
	line_clock += remain + jitter;
	while (line_clock >= line_cycles)
	{
		cur_line = (cur_line + 1) % num_lines;
		line_clock -= line_cycles;
		u32 vint = P(SPG_VBLANK_INT), vbl = P(SPG_VBLANK), hint = P(SPG_HBLANK_INT);
		u32 &status = P(SPG_STATUS);
		if (lo10(vint) == cur_line)
			raise(H_VBLANK_IN);
		if (hi10(vint) == cur_line)
		{
			if (on_vblank_out) on_vblank_out();
			raise(H_VBLANK_OUT);
		}
		if (lo10(vbl) == cur_line) status |= 1u << 13;
		if (hi10(vbl) == cur_line) status &= ~(1u << 13);
		status = (status & ~0x3FFu) | cur_line;
		u32 mode = (hint >> 12) & 3;
		if ((mode == 0 && cur_line == lo10(hint)) || mode == 2)
			raise(H_HBLANK);
		if (cur_line == 0)
		{
			if ((P(SPG_CONTROL) >> 4) & 1)
				status ^= 1u << 10;           // field number
			else
				status &= ~(1u << 10);
			if (on_vblank) on_vblank();
		}
	}
	return next_spg_interrupt();
}

} // namespace naomi2
